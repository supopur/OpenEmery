#pragma once
// One page's JavaScript: a QuickJS runtime of its own with a memory limit and a time limit, and
// nothing in it but the language and the `oe` object (docs/modding/html-ui.md "JavaScript").

#include "oe/model/ui_document.hpp"
#include "value.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace oe::webui {

inline constexpr std::size_t kScriptMemory = 32u << 20;
inline constexpr std::size_t kScriptStack = 256u << 10;
// Longer than this in one go is a script that hangs: it is stopped, and after three times for good.
inline constexpr double kScriptSeconds = 0.25;
inline constexpr int kScriptStrikes = 3;

class PageScript {
  public:
    using Log = std::function<void(const std::string&)>;
    using Send = std::function<void(std::uint32_t request, std::string name, std::vector<model::UiField> arguments)>;
    using Play = std::function<std::uint32_t(const std::string& file, float volume, bool loop)>;
    using Stop = std::function<void(std::uint32_t sound)>;
    PageScript(Log log, Send send, Play play, Stop stop);
    ~PageScript();
    PageScript(const PageScript&) = delete;
    PageScript& operator=(const PageScript&) = delete;

    bool run(const std::string& code, const std::string& name);
    // What the game's scripts wrote: a plain value, or all rows of a table (an array of objects).
    void set_data(const std::string& name, const Value& value, bool table);
    void event(const std::string& name, std::int32_t value, const std::string& text);
    void answer(std::uint32_t request, bool ok, const std::string& text);
    void key(const std::string& action);
    // Runs the timers that are due (oe.after, oe.every, actions nobody answered).
    void tick(double seconds);
    // Functions the page may call from its HTML: of the state object, and global ones.
    std::vector<std::string> functions();
    void call(const std::string& name, const std::vector<Value>& arguments);

    // The object given to oe.state(), with computed values worked out.
    Value state();
    // Something the HTML changed: `path` into the state object.
    void set_state(const std::vector<std::string>& path, const Value& value);

    bool changed() const; // the script ran since the last state()
    bool dead() const;    // stopped for good
    double take_ms();     // time spent since the last call
    std::size_t memory() const;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace oe::webui
