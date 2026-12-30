#include "bug_page.hpp"

#include "frontend.hpp"
#include "oe/codec/image/image.hpp"
#include "oe/crash/send.hpp"

#include <algorithm>

namespace oe::game {
namespace {

namespace color = ui::color;
using ui::Face;
using ui::UiRect;
using ui::VAlign;

constexpr const char* kPicture = "@bug";
constexpr std::uint32_t kWidest = 1920, kHighest = 1200;

// Smaller by averaging, to at most 1920 x 1200: screens of today have four times what anybody needs to see.
model::Image smaller(model::Image in) {
    const double by = std::max({1.0, static_cast<double>(in.width) / kWidest, static_cast<double>(in.height) / kHighest});
    if (by <= 1) {
        return in;
    }
    model::Image out{static_cast<std::uint32_t>(in.width / by), static_cast<std::uint32_t>(in.height / by), {}};
    out.rgba.reserve(std::size_t{out.width} * out.height * 4);
    for (std::uint32_t y = 0; y < out.height; ++y) {
        const auto y0 = static_cast<std::uint32_t>(y * by);
        const auto y1 = std::min(in.height, std::max(y0 + 1, static_cast<std::uint32_t>((y + 1) * by)));
        for (std::uint32_t x = 0; x < out.width; ++x) {
            const auto x0 = static_cast<std::uint32_t>(x * by);
            const auto x1 = std::min(in.width, std::max(x0 + 1, static_cast<std::uint32_t>((x + 1) * by)));
            std::uint32_t sum[3] = {};
            for (std::uint32_t sy = y0; sy < y1; ++sy) {
                for (std::uint32_t sx = x0; sx < x1; ++sx) {
                    for (std::size_t c = 0; c < 3; ++c) {
                        sum[c] += in.rgba[(std::size_t{sy} * in.width + sx) * 4 + c];
                    }
                }
            }
            const std::uint32_t n = (y1 - y0) * (x1 - x0);
            for (const std::uint32_t s : sum) {
                out.rgba.push_back(static_cast<std::uint8_t>((s + n / 2) / n));
            }
            out.rgba.push_back(255);
        }
    }
    return out;
}

} // namespace

void BugPage::open(Frontend& frontend, model::Image picture) {
    details_ = crash::bug_details();
    lines_.clear();
    for (std::size_t at = 0; at < details_.size();) {
        const auto end = std::min(details_.find('\n', at), details_.size());
        lines_.push_back(details_.substr(at, end - at));
        at = end + 1;
    }
    if (!picture.rgba.empty() || note_.empty()) {
        for (std::size_t i = 3; i < picture.rgba.size(); i += 4) {
            picture.rgba[i] = 255; // what the game drew half through is not see-through on the page
        }
        picture_ = smaller(std::move(picture));
        with_picture_ = true;
        frontend.assets.forget_picture(kPicture);
    }
    sent_ = false;
}

bool BugPage::draw(Frontend& ui) {
    auto& kit = ui.kit;
    const crash::BugSending sending = crash::bug_sending();
    if (waiting_ && !sending.busy) {
        waiting_ = false;
        if (sending.last == crash::Answer::Taken) {
            sent_ = true;
            note_.clear();
            picture_ = {};
            ui.assets.forget_picture(kPicture);
        }
    }
    const bool failed = !sending.busy && !sent_ && sending.last != crash::Answer::None &&
                        sending.last != crash::Answer::Taken;

    kit.fill(kit.screen(), color::kPanel, 0);
    kit.fill({0, 0, kit.width(), 124}, color::kFront, 0);
    const bool back = ui.header("Report a bug");
    const float x = ui.left(), right = ui.right(), top = 152, bottom = ui.bottom();
    const float split = x + (right - x) * 0.48f, column = split + 36;
    const ui::Text heading{.size = 22, .face = Face::Strong};

    kit.text({x, top, split, top + 32}, "What went wrong?", heading);
    const float middle = top + 44 + (bottom - top) * 0.36f;
    kit.text_area("note", {x, top + 44, split, middle}, note_,
                  "What did you do, what happened, and what should have happened?", 2000);
    if (!note_.empty()) {
        sent_ = false;
    }

    kit.text({x, middle + 24, split, middle + 56}, "Sent with it", heading);
    const UiRect well{x, middle + 68, split, bottom};
    kit.fill(well, color::kWell);
    const float shift = kit.begin_scroll("details", {well.x0, well.y0 + 4, well.x1, well.y1 - 4});
    float y = well.y0 + 14;
    const ui::Text style{.size = 17, .color = color::kInk2, .v = VAlign::Top, .wrap = true};
    for (const std::string& line : lines_) {
        const float h = line.empty() ? 12 : kit.text_height(line, well.width() - 60, style);
        if (y + shift < well.y1 && y + shift + h > well.y0) {
            kit.text({well.x0 + 18, y + shift, well.x1 - 42, y + shift + h}, line, style);
        }
        y += h + 2;
    }
    kit.end_scroll(y + 10);

    kit.text({column, top, right, top + 32}, "Picture", heading);
    const UiRect frame{column, top + 44, right, bottom};
    if (picture_.rgba.empty()) {
        kit.fill(frame, color::kWell);
        kit.text({frame.x0 + 24, frame.y0 + 18, frame.x1 - 24, frame.y0 + 80},
                 "None. To send one, report from the Esc menu while you play.", style);
    } else {
        if (!ui.assets.holds(kPicture)) {
            ui.assets.put_picture(kPicture, picture_);
        }
        const float by = std::min(frame.width() / static_cast<float>(picture_.width),
                                  frame.height() / static_cast<float>(picture_.height));
        const UiRect at{frame.x0, frame.y0, frame.x0 + static_cast<float>(picture_.width) * by,
                        frame.y0 + static_cast<float>(picture_.height) * by};
        kit.picture(at, kPicture);
        if (!with_picture_) {
            kit.fill(at, ui::rgb(0x0f1214, 200), 0);
        }
        kit.text({right - 260, top, right - 76, top + 32}, "Send it", {.size = 19, .h = ui::HAlign::Right});
        kit.toggle("picture", {right - 60, top, right, top + 32}, with_picture_, !sending.busy);
    }

    const float foot = kit.height() - 86;
    const bool empty = note_.find_first_not_of(" \n") == std::string::npos;
    if (kit.button("Send", {right - 130, foot, right, foot + 50}, ui::Look::Main, !empty && !sending.busy)) {
        crash::BugReport report{note_, details_, {}};
        if (with_picture_ && !picture_.rgba.empty()) {
            if (auto file = codec::image::write_jpeg(picture_, 85)) {
                const auto* bytes = reinterpret_cast<const std::uint8_t*>(file->data());
                report.picture.assign(bytes, bytes + file->size());
            }
        }
        crash::send_bug(std::move(report));
        waiting_ = true;
    }
    kit.text({x, foot, right - 160, foot + 50},
             sending.busy ? "Sending the report."
             : sent_      ? "Sent. Thank you!"
             : failed     ? crash::explain(sending.last)
                          : "Nothing is sent until you press Send.",
             {.size = 18, .color = failed ? color::kBad : color::kInk2});
    return back;
}

} // namespace oe::game
