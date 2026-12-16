#include "oe/editor/command_stack.hpp"

#include <algorithm>
#include <random>

namespace oe::editor {
namespace {

constexpr std::string_view kTransaction = "transaction";
constexpr std::string_view kInverse = "inverse";

// Several commands as one step.
class Transaction final : public Command {
  public:
    Transaction(std::string label, std::vector<std::unique_ptr<Command>> commands)
        : label_(std::move(label)), commands_(std::move(commands)) {}

    std::string_view type() const override { return kTransaction; }
    std::string label() const override { return label_; }
    void apply(Document& document) override {
        for (auto& c : commands_) {
            c->apply(document);
        }
    }
    void revert(Document& document) override {
        for (auto c = commands_.rbegin(); c != commands_.rend(); ++c) {
            (*c)->revert(document);
        }
    }
    void parts(std::vector<std::string>& out) const override {
        for (const auto& c : commands_) {
            c->parts(out);
        }
    }
    std::size_t bytes() const override {
        std::size_t n = sizeof(*this) + label_.capacity() + commands_.capacity() * sizeof(commands_[0]);
        for (const auto& c : commands_) {
            n += c->bytes();
        }
        return n;
    }
    void write(ByteWriter& out) const override {
        out.text(label_);
        out.u32(static_cast<std::uint32_t>(commands_.size()));
        for (const auto& c : commands_) {
            const Bytes b = CommandStack::write_command(*c);
            out.u32(static_cast<std::uint32_t>(b.size()));
            out.bytes(b);
        }
    }

  private:
    std::string label_;
    std::vector<std::unique_ptr<Command>> commands_;
};

// Takes another command back: recovery of an undo whose step was made before the journal began.
class Inverse final : public Command {
  public:
    explicit Inverse(std::unique_ptr<Command> command) : command_(std::move(command)) {}

    std::string_view type() const override { return kInverse; }
    std::string label() const override { return "Undo " + command_->label(); }
    void apply(Document& document) override { command_->revert(document); }
    void revert(Document& document) override { command_->apply(document); }
    void parts(std::vector<std::string>& out) const override { command_->parts(out); }
    std::size_t bytes() const override { return sizeof(*this) + command_->bytes(); }
    void write(ByteWriter& out) const override { out.bytes(CommandStack::write_command(*command_)); }

  private:
    std::unique_ptr<Command> command_;
};

std::unique_ptr<Command> read_nested(ByteView data, const CommandRegistry& registry, int depth) {
    ByteReader in(data);
    const auto type = read_text(in);
    if (!type || depth > 4) {
        return nullptr;
    }
    if (*type == kTransaction) {
        auto label = read_text(in);
        const auto count = in.u32();
        if (!label || !count) {
            return nullptr;
        }
        std::vector<std::unique_ptr<Command>> commands;
        for (std::uint32_t i = 0; i < *count; ++i) {
            const auto size = in.u32();
            const auto bytes = size ? in.bytes(*size) : std::nullopt;
            auto c = bytes ? read_nested(*bytes, registry, depth + 1) : nullptr;
            if (!c) {
                return nullptr;
            }
            commands.push_back(std::move(c));
        }
        return in.at_end() ? std::make_unique<Transaction>(std::move(*label), std::move(commands)) : nullptr;
    }
    if (*type == kInverse) {
        const auto rest = in.bytes(in.remaining());
        auto c = rest ? read_nested(*rest, registry, depth + 1) : nullptr;
        return c ? std::make_unique<Inverse>(std::move(c)) : nullptr;
    }
    const auto* loader = registry.find(*type);
    if (!loader) {
        return nullptr;
    }
    auto command = (*loader)(in);
    return in.at_end() ? std::move(command) : nullptr;
}

} // namespace

Bytes CommandStack::write_command(const Command& command) {
    ByteWriter out;
    out.text(command.type());
    command.write(out);
    return out.take();
}

std::unique_ptr<Command> CommandStack::read_command(ByteView data, const CommandRegistry& registry) {
    return read_nested(data, registry, 0);
}

CommandStack::CommandStack(Document& document, Options options)
    : document_(document), options_(std::move(options)) {
    // A random upper half: the serials of this run are never those in an older run's journal.
    std::random_device random;
    next_serial_ = (std::uint64_t{random()} << 32) | 1;
}

CommandStack::~CommandStack() {
    if (file_.is_open()) {
        file_.close();
        std::error_code ignored;
        std::filesystem::remove(options_.spill_file, ignored);
    }
}

void CommandStack::push(std::unique_ptr<Command> command) {
    if (!command) {
        return;
    }
    if (depth_ > 0) {
        command->apply(document_);
        // The pushes of one drag are one, as outside a transaction.
        if (transaction_.empty() || !transaction_.back()->merge(*command)) {
            transaction_.push_back(std::move(command));
        }
        return;
    }
    Selection before = document_.selection();
    command->apply(document_);
    drop_redo();
    const Bytes written = listener_ ? write_command(*command) : Bytes{};
    if (merge_step(*command, before)) {
        if (listener_) {
            listener_(Change::Merge, steps_[position_ - 1].serial, written);
        }
    } else {
        add_step(std::move(command), std::move(before), next_serial_++);
        if (listener_) {
            listener_(Change::Apply, steps_[position_ - 1].serial, written);
        }
    }
    sealed_ = false;
    enforce_cap();
}

void CommandStack::begin(std::string label) {
    if (depth_++ == 0) {
        transaction_label_ = std::move(label);
        transaction_selection_ = document_.selection();
    }
}

void CommandStack::end() {
    if (depth_ == 0 || --depth_ > 0 || transaction_.empty()) {
        return;
    }
    auto command = std::make_unique<Transaction>(std::move(transaction_label_), std::move(transaction_));
    transaction_.clear();
    drop_redo();
    add_step(std::move(command), std::move(transaction_selection_), next_serial_++);
    tell(Change::Apply, steps_[position_ - 1]);
    sealed_ = true;
    enforce_cap();
}

void CommandStack::abort() {
    if (depth_ == 0) {
        return;
    }
    depth_ = 0;
    for (auto c = transaction_.rbegin(); c != transaction_.rend(); ++c) {
        (*c)->revert(document_);
    }
    transaction_.clear();
    document_.selection() = transaction_selection_;
}

bool CommandStack::undo() {
    if (!can_undo() || !load(position_ - 1)) {
        return false;
    }
    Step& step = steps_[position_ - 1];
    step.command->revert(document_);
    for (const auto& p : step.parts) {
        set_part(p.part, p.before);
    }
    if (step.selection) {
        document_.selection() = step.selection->before;
    }
    --position_;
    sealed_ = true;
    tell(Change::Undo, step);
    enforce_cap();
    return true;
}

bool CommandStack::redo() {
    if (!can_redo() || !load(position_)) {
        return false;
    }
    Step& step = steps_[position_];
    step.command->apply(document_);
    for (const auto& p : step.parts) {
        set_part(p.part, p.after);
    }
    if (step.selection) {
        document_.selection() = step.selection->after;
    }
    ++position_;
    sealed_ = true;
    tell(Change::Redo, step);
    enforce_cap();
    return true;
}

void CommandStack::jump(std::size_t position) {
    position = std::min(position, steps_.size());
    while (position_ > position && undo()) {
    }
    while (position_ < position && redo()) {
    }
}

void CommandStack::clear() {
    position_ = 0;
    drop_redo();
    part_ids_.clear();
    part_names_.clear();
    part_now_.clear();
    part_saved_.clear();
    dirty_parts_ = 0;
    unsaved_ = false;
    saved_state_ = 0;
    sealed_ = true;
}

void CommandStack::replay(Change change, std::uint64_t serial, std::unique_ptr<Command> command) {
    const Listener listener = std::exchange(listener_, {});
    const bool top = position_ > 0 && steps_[position_ - 1].serial == serial;
    const bool next = position_ < steps_.size() && steps_[position_].serial == serial;
    if (change == Change::Undo && top) {
        undo();
    } else if (change == Change::Redo && next) {
        redo();
    } else if (change == Change::Merge && top) {
        sealed_ = false;
        push(std::move(command));
    } else {
        // A new step; so is an undo or redo of a step this history does not hold.
        sealed_ = true;
        if (change == Change::Undo) {
            command = std::make_unique<Inverse>(std::move(command));
            serial = next_serial_++;
        }
        Selection before = document_.selection();
        command->apply(document_);
        drop_redo();
        add_step(std::move(command), std::move(before), serial);
        enforce_cap();
    }
    sealed_ = true;
    listener_ = listener;
}

std::vector<std::string> CommandStack::dirty_parts() const {
    std::vector<std::string> out;
    for (std::size_t i = 0; i < part_now_.size(); ++i) {
        if (part_now_[i] != part_saved_[i]) {
            out.push_back(part_names_[i]);
        }
    }
    std::sort(out.begin(), out.end());
    return out;
}

void CommandStack::mark_saved() {
    part_saved_ = part_now_;
    dirty_parts_ = 0;
    unsaved_ = false;
    saved_state_ = state_at(position_);
    sealed_ = true; // a later change must not merge into the saved step
}

void CommandStack::set_part(std::uint32_t part, std::uint64_t revision) {
    const bool was = part_now_[part] != part_saved_[part];
    part_now_[part] = revision;
    const bool is = revision != part_saved_[part];
    if (is != was) {
        is ? ++dirty_parts_ : --dirty_parts_;
    }
}

// Gives the step's parts the step's (new) revision.
void CommandStack::apply_parts(Step& step, const Command& command) {
    std::vector<std::string> names;
    command.parts(names);
    for (const auto& name : names) {
        const auto [at, added] = part_ids_.try_emplace(name, static_cast<std::uint32_t>(part_names_.size()));
        if (added) {
            part_names_.push_back(name);
            part_now_.push_back(0);
            part_saved_.push_back(0);
        }
        const std::uint32_t part = at->second;
        const auto known = std::find_if(step.parts.begin(), step.parts.end(),
                                        [&](const PartChange& p) { return p.part == part; });
        if (known == step.parts.end()) {
            step.parts.push_back({part, part_now_[part], step.revision});
        }
    }
    for (auto& p : step.parts) {
        p.after = step.revision;
        set_part(p.part, p.after);
    }
}

// Updates the step's share of memory_.
void CommandStack::account(Step& step) {
    memory_ -= step.own_bytes + (step.command ? step.command_bytes : 0);
    step.own_bytes = sizeof(Step) + step.label.capacity() + step.parts.capacity() * sizeof(PartChange);
    if (step.selection) {
        step.own_bytes += sizeof(SelectionChange) +
                          (step.selection->before.size() + step.selection->after.size()) * sizeof(ElementId);
    }
    step.command_bytes = step.command ? step.command->bytes() : step.command_bytes;
    memory_ += step.own_bytes + (step.command ? step.command_bytes : 0);
}

void CommandStack::add_step(std::unique_ptr<Command> command, Selection before, std::uint64_t serial) {
    Step step;
    step.label = command->label();
    step.serial = serial;
    step.revision = next_serial_++;
    apply_parts(step, *command);
    if (before != document_.selection()) {
        step.selection =
            std::make_unique<SelectionChange>(SelectionChange{std::move(before), document_.selection()});
    }
    step.command = std::move(command);
    steps_.push_back(std::move(step));
    account(steps_.back());
    if (resident_from_ == resident_to_) {
        resident_from_ = position_;
    }
    ++position_;
    resident_to_ = position_;
}

bool CommandStack::merge_step(Command& command, const Selection& before) {
    if (sealed_ || position_ == 0) {
        return false;
    }
    Step& step = steps_[position_ - 1];
    if (!step.command || !step.command->merge(command)) {
        return false;
    }
    step.revision = next_serial_++;
    step.disk_offset = -1; // what the file holds of it is old
    step.label = step.command->label();
    apply_parts(step, command);
    if (step.selection) {
        step.selection->after = document_.selection();
    } else if (before != document_.selection()) {
        step.selection = std::make_unique<SelectionChange>(SelectionChange{before, document_.selection()});
    }
    account(step);
    return true;
}

void CommandStack::drop_redo() {
    while (steps_.size() > position_) {
        const Step& step = steps_.back();
        memory_ -= step.own_bytes + (step.command ? step.command_bytes : 0);
        on_disk_ -= step.command ? 0 : 1;
        steps_.pop_back();
    }
    resident_to_ = std::min(resident_to_, position_);
    resident_from_ = std::min(resident_from_, resident_to_);
}

bool CommandStack::load(std::size_t index) {
    Step& step = steps_[index];
    if (step.command) {
        return true;
    }
    Bytes data(step.disk_size);
    file_.clear();
    file_.seekg(step.disk_offset);
    file_.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(data.size()));
    if (!file_) {
        problem_ = "cannot read an old undo step back from " + options_.spill_file.filename().string();
        return false;
    }
    step.command = read_command(data, document_.commands());
    if (!step.command) {
        problem_ = "an old undo step on disk is damaged";
        return false;
    }
    --on_disk_;
    step.command_bytes = step.command->bytes();
    memory_ += step.command_bytes;
    if (resident_from_ == resident_to_) {
        resident_from_ = index;
        resident_to_ = index + 1;
    } else if (index + 1 == resident_from_) {
        resident_from_ = index;
    } else if (index == resident_to_) {
        ++resident_to_;
    }
    return true;
}

bool CommandStack::spill(Step& step) {
    if (step.disk_offset < 0) {
        if (!file_.is_open()) {
            std::error_code ignored;
            std::filesystem::create_directories(options_.spill_file.parent_path(), ignored);
            file_.open(options_.spill_file,
                       std::ios::in | std::ios::out | std::ios::binary | std::ios::trunc);
        }
        const Bytes data = write_command(*step.command);
        file_.clear();
        file_.seekp(file_end_);
        file_.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
        if (!file_) {
            problem_ = "cannot move old undo steps to disk; they stay in memory";
            return false;
        }
        step.disk_offset = file_end_;
        step.disk_size = static_cast<std::uint32_t>(data.size());
        file_end_ += static_cast<std::int64_t>(data.size());
    }
    memory_ -= step.command_bytes;
    step.command.reset();
    ++on_disk_;
    return true;
}

// Moves the steps farthest from the present to disk. The one to undo and the one to redo stay.
void CommandStack::enforce_cap() {
    if (options_.spill_file.empty()) {
        return;
    }
    while (memory_ > options_.memory_cap && resident_from_ < resident_to_) {
        const bool low = resident_from_ + 1 < position_;
        const bool high = resident_to_ > position_ + 1;
        if (low && (!high || position_ - resident_from_ >= resident_to_ - position_)) {
            if (!spill(steps_[resident_from_])) {
                return;
            }
            ++resident_from_;
        } else if (high) {
            if (!spill(steps_[resident_to_ - 1])) {
                return;
            }
            --resident_to_;
        } else {
            return;
        }
    }
}

void CommandStack::tell(Change change, const Step& step) {
    if (listener_ && step.command) {
        listener_(change, step.serial, write_command(*step.command));
    }
}

} // namespace oe::editor
