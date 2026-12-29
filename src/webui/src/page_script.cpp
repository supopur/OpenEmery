#include "page_script.hpp"

#include <quickjs.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <utility>

namespace oe::webui {
namespace {

using Clock = std::chrono::steady_clock;

constexpr int kMaxDepth = 8;
constexpr int kMaxNodes = 50000;

// The `oe` object. `native` is what C++ gives; the returned functions are what C++ calls.
constexpr const char* kPrelude = R"js(
(function (native) {
  "use strict";
  let state = {}, now = 0, nextId = 1;
  const pending = new Map(), handlers = new Map(), keys = new Map(), timers = new Map();
  const data = {}, tables = new Map();
  class Computed { constructor(f) { this.f = f; } }
  const table = name => {
    let t = tables.get(name);
    if (!t) { t = []; tables.set(name, t); data[name] = t; }
    return t;
  };
  const say = (...a) => native.log(a.map(x => {
    if (x instanceof Error) return x.message + "\n" + x.stack;
    if (typeof x !== "object" || x === null) return String(x);
    try { return JSON.stringify(x); } catch (e) { return String(x); }
  }).join(" "));
  const guard = (f, ...a) => {
    try {
      const r = f(...a);
      if (r instanceof Promise) r.catch(say);
    } catch (e) { say(e); }
  };
  const add = (map, name, f) => {
    if (typeof f !== "function") throw new TypeError("a function is needed");
    if (!map.has(name)) map.set(name, []);
    map.get(name).push(f);
  };
  const timer = (seconds, f, every) => {
    if (typeof f !== "function") throw new TypeError("a function is needed");
    const wait = Math.max(0.05, Number(seconds) || 0), id = nextId++;
    timers.set(id, { at: now + wait, f, every: every ? wait : 0 });
    return id;
  };
  const oe = {
    data,
    table,
    state(o) { if (typeof o !== "object" || o === null) throw new TypeError("oe.state needs an object"); return state = o; },
    computed: f => new Computed(f),
    on: (name, f) => add(handlers, String(name), f),
    onKey: (action, f) => add(keys, String(action), f),
    after: (s, f) => timer(s, f, false),
    every: (s, f) => timer(s, f, true),
    cancel: id => timers.delete(id),
    log: say,
    play(file, options) {
      const o = options || {}, v = o.volume === undefined ? 1 : Number(o.volume);
      return native.play(String(file), v >= 0 ? Math.min(v, 1) : 0, !!o.loop);
    },
    stop: id => native.stop(Number(id) || 0),
    send(name, args) {
      const flat = [];
      for (const [k, v] of Object.entries(args || {})) {
        if (v === null || v === undefined) continue;
        if (!["number", "string", "boolean"].includes(typeof v))
          return Promise.reject(new TypeError("oe.send: " + k + " must be a number, a string or a boolean"));
        flat.push(k, v);
      }
      const request = nextId++;
      return new Promise(done => {
        pending.set(request, { done, until: now + 10 });
        native.send(request, String(name), flat);
      });
    },
  };
  Object.freeze(oe);
  Object.defineProperty(globalThis, "oe", { value: oe });
  Object.defineProperty(globalThis, "console", { value: Object.freeze({ log: say, warn: say, error: say, info: say }) });
  const finish = (request, ok, text) => {
    const p = pending.get(request);
    if (p) { pending.delete(request); p.done({ ok, text, error: ok ? "" : text }); }
  };
  return {
    setData(name, value, isTable) {
      if (isTable) { const t = table(name); t.length = 0; for (const r of value) t.push(r); }
      else data[name] = value;
    },
    event(name, value, text) { for (const f of handlers.get(name) || []) guard(f, value, text); },
    answer: finish,
    key(action) { for (const f of keys.get(action) || []) guard(f); },
    tick(t) {
      let ran = false;
      now = t;
      for (const [id, x] of [...timers]) {
        if (x.at > now || !timers.has(id)) continue;
        if (x.every) x.at = now + x.every; else timers.delete(id);
        ran = true;
        guard(x.f);
      }
      for (const [id, p] of [...pending]) if (p.until <= now) { ran = true; finish(id, false, "no answer"); }
      return ran;
    },
    functions() {
      const own = Object.keys(state).filter(k => typeof state[k] === "function");
      return own.concat(Object.keys(globalThis).filter(k => typeof globalThis[k] === "function" && !own.includes(k)));
    },
    call(name, args) {
      const f = typeof state[name] === "function" ? state[name] : globalThis[name];
      if (typeof f === "function") guard(f.bind(state), ...args);
    },
    state() {
      for (const k of Object.keys(state)) {
        const c = state[k];
        if (c instanceof Computed)
          Object.defineProperty(state, k, { enumerable: true, configurable: true,
            get() { try { return c.f(); } catch (e) { say(e); return null; } } });
      }
      return state;
    },
    setState(path, value) {
      let o = state;
      for (let i = 0; i + 1 < path.length; ++i) { o = o[path[i]]; if (typeof o !== "object" || o === null) return; }
      try { o[path[path.length - 1]] = value; } catch (e) { say(e); }
    },
  };
})
)js";

} // namespace

// --- Values ---------------------------------------------------------------------------

Value Value::of(bool v) {
    Value out;
    out.kind = Kind::Bool;
    out.boolean = v;
    return out;
}
Value Value::of(double v) {
    Value out;
    out.kind = Kind::Number;
    out.number = v;
    return out;
}
Value Value::of(std::string v) {
    Value out;
    out.kind = Kind::Text;
    out.text = std::move(v);
    return out;
}
const Value* Value::find(const std::string& name) const {
    for (const Member& m : members) {
        if (m.name == name) {
            return &m.value;
        }
    }
    return nullptr;
}
Value* Value::find(const std::string& name) {
    return const_cast<Value*>(std::as_const(*this).find(name));
}
bool operator==(const Value& a, const Value& b) {
    return a.kind == b.kind && a.boolean == b.boolean && a.number == b.number && a.text == b.text &&
           a.items == b.items &&
           std::equal(a.members.begin(), a.members.end(), b.members.begin(), b.members.end(),
                      [](const Member& x, const Member& y) { return x.name == y.name && x.value == y.value; });
}

// --- The script -----------------------------------------------------------------------

struct PageScript::Impl {
    Log log;
    Send send;
    Play play;
    Stop stop;
    JSRuntime* runtime = nullptr;
    JSContext* context = nullptr;
    JSValue api = JS_UNDEFINED;
    Clock::time_point deadline{};
    int depth = 0; // entries into the script that are running
    int strikes = 0;
    bool stopped = false; // the interrupt handler ended the running call
    bool dead = false;
    bool changed = true;
    double ms = 0;
    double next_tick = 0;

    // Time and nesting of one entry into the script.
    struct Entry {
        Impl& s;
        Clock::time_point start = Clock::now();
        explicit Entry(Impl& impl) : s(impl) {
            if (s.depth++ == 0) {
                s.stopped = false;
                s.deadline = start + std::chrono::duration_cast<Clock::duration>(
                                         std::chrono::duration<double>(kScriptSeconds));
                JS_UpdateStackTop(s.runtime);
            }
        }
        ~Entry() {
            if (--s.depth > 0) {
                return;
            }
            s.changed = true;
            s.ms += std::chrono::duration<double, std::milli>(Clock::now() - start).count();
            if (s.stopped && ++s.strikes >= kScriptStrikes && !s.dead) {
                s.dead = true;
                s.log("the page's script was stopped for good: it hung " + std::to_string(kScriptStrikes) + " times");
            }
        }
    };

    static Impl& self(JSContext* c) { return *static_cast<Impl*>(JS_GetContextOpaque(c)); }

    std::string text(JSValueConst v) {
        std::size_t n = 0;
        const char* s = JS_ToCStringLen(context, &n, v);
        std::string out = s ? std::string(s, n) : std::string();
        if (s) {
            JS_FreeCString(context, s);
        } else {
            JS_FreeValue(context, JS_GetException(context));
        }
        return out;
    }

    void report() {
        const JSValue e = JS_GetException(context);
        if (stopped) {
            log("the page's script took too long and was stopped");
        }
        std::string line = text(e);
        if (JS_IsObject(e)) {
            const JSValue stack = JS_GetPropertyStr(context, e, "stack");
            if (JS_IsString(stack)) {
                line += "\n" + text(stack);
            }
            JS_FreeValue(context, stack);
        }
        JS_FreeValue(context, e);
        log(line);
    }

    void run_jobs() { // promises
        JSContext* c = nullptr;
        while (JS_IsJobPending(runtime) && Clock::now() < deadline) {
            if (JS_ExecutePendingJob(runtime, &c) < 0) {
                report();
            }
        }
    }

    JSValue make(const Value& v) {
        switch (v.kind) {
        case Value::Kind::Null: return JS_NULL;
        case Value::Kind::Bool: return JS_NewBool(context, v.boolean);
        case Value::Kind::Number: return JS_NewNumber(context, v.number);
        case Value::Kind::Text: return JS_NewStringLen(context, v.text.data(), v.text.size());
        case Value::Kind::Array: {
            const JSValue a = JS_NewArray(context);
            for (std::size_t i = 0; i < v.items.size(); ++i) {
                JS_SetPropertyUint32(context, a, static_cast<std::uint32_t>(i), make(v.items[i]));
            }
            return a;
        }
        case Value::Kind::Object: {
            const JSValue o = JS_NewObject(context);
            for (const Member& m : v.members) {
                JS_SetPropertyStr(context, o, m.name.c_str(), make(m.value));
            }
            return o;
        }
        }
        return JS_UNDEFINED;
    }

    Value read(JSValueConst v, int level, int& nodes) {
        Value out;
        if (level > kMaxDepth || ++nodes > kMaxNodes) {
            return out;
        }
        if (JS_IsBool(v)) {
            return Value::of(JS_ToBool(context, v) > 0);
        }
        if (JS_IsNumber(v)) {
            double d = 0;
            JS_ToFloat64(context, &d, v);
            return Value::of(d);
        }
        if (JS_IsString(v)) {
            return Value::of(text(v));
        }
        if (!JS_IsObject(v) || JS_IsFunction(context, v)) {
            return out;
        }
        if (JS_IsArray(v)) {
            out.kind = Value::Kind::Array;
            std::int64_t n = 0;
            JS_GetLength(context, v, &n);
            for (std::int64_t i = 0; i < n && nodes <= kMaxNodes; ++i) {
                const JSValue item = JS_GetPropertyUint32(context, v, static_cast<std::uint32_t>(i));
                if (JS_IsException(item)) {
                    report();
                    break;
                }
                out.items.push_back(read(item, level + 1, nodes));
                JS_FreeValue(context, item);
            }
            return out;
        }
        out.kind = Value::Kind::Object;
        JSPropertyEnum* names = nullptr;
        std::uint32_t n = 0;
        if (JS_GetOwnPropertyNames(context, &names, &n, v, JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) < 0) {
            report();
            return out;
        }
        for (std::uint32_t i = 0; i < n && nodes <= kMaxNodes; ++i) {
            const JSValue item = JS_GetProperty(context, v, names[i].atom);
            if (JS_IsException(item)) {
                report();
                break;
            }
            if (!JS_IsFunction(context, item)) {
                const char* name = JS_AtomToCString(context, names[i].atom);
                if (name) {
                    out.members.push_back({name, read(item, level + 1, nodes)});
                    JS_FreeCString(context, name);
                }
            }
            JS_FreeValue(context, item);
        }
        JS_FreePropertyEnum(context, names, n);
        return out;
    }

    // Calls one of the prelude's functions; takes the arguments. Undefined on an error.
    JSValue call(const char* name, std::vector<JSValue> arguments) {
        JSValue result = JS_UNDEFINED;
        if (!dead) {
            const JSValue f = JS_GetPropertyStr(context, api, name);
            result = JS_Call(context, f, JS_UNDEFINED, static_cast<int>(arguments.size()), arguments.data());
            JS_FreeValue(context, f);
            if (JS_IsException(result)) {
                report();
                result = JS_UNDEFINED;
            }
            run_jobs();
        }
        for (const JSValue a : arguments) {
            JS_FreeValue(context, a);
        }
        return result;
    }
    void invoke(const char* name, std::vector<JSValue> arguments) {
        JS_FreeValue(context, call(name, std::move(arguments)));
    }
    JSValue string(const std::string& s) { return JS_NewStringLen(context, s.data(), s.size()); }

    static JSValue native_log(JSContext* c, JSValueConst, int argc, JSValueConst* argv) {
        if (argc > 0) {
            self(c).log(self(c).text(argv[0]).substr(0, 2000));
        }
        return JS_UNDEFINED;
    }
    static JSValue native_play(JSContext* c, JSValueConst, int argc, JSValueConst* argv) {
        double volume = 0;
        if (argc < 3 || JS_ToFloat64(c, &volume, argv[1]) < 0) {
            return JS_UNDEFINED;
        }
        Impl& s = self(c);
        return JS_NewUint32(c, s.play(s.text(argv[0]), static_cast<float>(volume), JS_ToBool(c, argv[2]) > 0));
    }
    static JSValue native_stop(JSContext* c, JSValueConst, int argc, JSValueConst* argv) {
        std::uint32_t sound = 0;
        if (argc > 0 && JS_ToUint32(c, &sound, argv[0]) == 0) {
            self(c).stop(sound);
        }
        return JS_UNDEFINED;
    }
    static JSValue native_send(JSContext* c, JSValueConst, int argc, JSValueConst* argv) {
        Impl& s = self(c);
        std::int32_t request = 0;
        if (argc < 3 || JS_ToInt32(c, &request, argv[0]) < 0) {
            return JS_UNDEFINED;
        }
        int nodes = 0;
        const Value flat = s.read(argv[2], 0, nodes);
        std::vector<model::UiField> arguments;
        for (std::size_t i = 0; i + 1 < flat.items.size(); i += 2) {
            const Value& v = flat.items[i + 1];
            model::UiField f;
            f.name = flat.items[i].text;
            if (v.kind == Value::Kind::Bool) {
                f.type = model::UiValueType::Bool;
                f.integer = v.boolean ? 1 : 0;
            } else if (v.kind == Value::Kind::Text) {
                f.type = model::UiValueType::Text;
                f.text = v.text;
            } else if (!std::isfinite(v.number) || std::abs(v.number) > 2e9) {
                return JS_ThrowRangeError(c, "oe.send: %s is not a usable number", f.name.c_str());
            } else if (v.number == std::floor(v.number)) {
                f.integer = static_cast<std::int32_t>(v.number);
            } else {
                f.type = model::UiValueType::Float;
                f.number = static_cast<float>(v.number);
            }
            if (!model::is_ui_name(f.name) || f.text.size() > model::kMaxUiText) {
                return JS_ThrowRangeError(c, "oe.send: a bad name or a text over 512 bytes");
            }
            arguments.push_back(std::move(f));
        }
        const std::string name = s.text(argv[1]);
        if (!model::is_ui_name(name) || arguments.size() > model::kMaxUiArguments) {
            return JS_ThrowRangeError(c, "oe.send: a bad action name or more than 16 arguments");
        }
        s.send(static_cast<std::uint32_t>(request), name, std::move(arguments));
        return JS_UNDEFINED;
    }
};

PageScript::PageScript(Log log, Send send, Play play, Stop stop) : impl_(std::make_unique<Impl>()) {
    Impl& s = *impl_;
    s.log = std::move(log);
    s.send = std::move(send);
    s.play = std::move(play);
    s.stop = std::move(stop);
    s.runtime = JS_NewRuntime();
    JS_SetMemoryLimit(s.runtime, kScriptMemory);
    JS_SetMaxStackSize(s.runtime, kScriptStack);
    JS_SetInterruptHandler(
        s.runtime,
        [](JSContext*, void* opaque) -> int {
            Impl& i = *static_cast<Impl*>(opaque);
            i.stopped = i.stopped || Clock::now() > i.deadline;
            return i.stopped;
        },
        &s);
    // The language only. There is no module loader, so `import` finds nothing.
    JSContext* c = s.context = JS_NewContextRaw(s.runtime);
    JS_SetContextOpaque(c, &s);
    JS_AddIntrinsicBaseObjects(c);
    JS_AddIntrinsicDate(c);
    JS_AddIntrinsicEval(c);
    JS_AddIntrinsicRegExpCompiler(c);
    JS_AddIntrinsicRegExp(c);
    JS_AddIntrinsicJSON(c);
    JS_AddIntrinsicProxy(c);
    JS_AddIntrinsicMapSet(c);
    JS_AddIntrinsicTypedArrays(c);
    JS_AddIntrinsicPromise(c);

    const Impl::Entry entry(s);
    const std::string prelude = kPrelude;
    const JSValue make = JS_Eval(c, prelude.c_str(), prelude.size(), "oe", JS_EVAL_TYPE_GLOBAL);
    JSValue native = JS_NewObject(c);
    JS_SetPropertyStr(c, native, "log", JS_NewCFunction(c, Impl::native_log, "log", 1));
    JS_SetPropertyStr(c, native, "send", JS_NewCFunction(c, Impl::native_send, "send", 3));
    JS_SetPropertyStr(c, native, "play", JS_NewCFunction(c, Impl::native_play, "play", 3));
    JS_SetPropertyStr(c, native, "stop", JS_NewCFunction(c, Impl::native_stop, "stop", 1));
    s.api = JS_Call(c, make, JS_UNDEFINED, 1, &native);
    if (JS_IsException(s.api)) {
        s.report();
        s.dead = true;
    }
    JS_FreeValue(c, native);
    JS_FreeValue(c, make);
}

PageScript::~PageScript() {
    JS_FreeValue(impl_->context, impl_->api);
    JS_FreeContext(impl_->context);
    JS_FreeRuntime(impl_->runtime);
}

bool PageScript::run(const std::string& code, const std::string& name) {
    Impl& s = *impl_;
    if (s.dead) {
        return false;
    }
    const Impl::Entry entry(s);
    const JSValue r = JS_Eval(s.context, code.c_str(), code.size(), name.c_str(), JS_EVAL_TYPE_GLOBAL);
    const bool ok = !JS_IsException(r);
    if (!ok) {
        s.report();
    }
    JS_FreeValue(s.context, r);
    s.run_jobs();
    return ok;
}

void PageScript::set_data(const std::string& name, const Value& value, bool table) {
    Impl& s = *impl_;
    const Impl::Entry entry(s);
    s.invoke("setData", {s.string(name), s.make(value), JS_NewBool(s.context, table)});
}

void PageScript::event(const std::string& name, std::int32_t value, const std::string& text) {
    Impl& s = *impl_;
    const Impl::Entry entry(s);
    s.invoke("event", {s.string(name), JS_NewInt32(s.context, value), s.string(text)});
}

void PageScript::answer(std::uint32_t request, bool ok, const std::string& text) {
    Impl& s = *impl_;
    const Impl::Entry entry(s);
    s.invoke("answer", {JS_NewUint32(s.context, request), JS_NewBool(s.context, ok), s.string(text)});
}

void PageScript::key(const std::string& action) {
    Impl& s = *impl_;
    const Impl::Entry entry(s);
    s.invoke("key", {s.string(action)});
}

void PageScript::tick(double seconds) {
    Impl& s = *impl_;
    if (s.dead || seconds < s.next_tick) {
        return;
    }
    s.next_tick = seconds + 0.1; // timers are looked at ten times a second
    const bool was_changed = s.changed;
    bool ran = false;
    {
        const Impl::Entry entry(s);
        const JSValue v = s.call("tick", {JS_NewFloat64(s.context, seconds)});
        ran = JS_IsBool(v) && JS_ToBool(s.context, v) > 0;
        JS_FreeValue(s.context, v);
    }
    s.changed = was_changed || ran;
}

std::vector<std::string> PageScript::functions() {
    Impl& s = *impl_;
    const Impl::Entry entry(s);
    const JSValue v = s.call("functions", {});
    int nodes = 0;
    std::vector<std::string> out;
    for (Value& name : s.read(v, 0, nodes).items) {
        out.push_back(std::move(name.text));
    }
    JS_FreeValue(s.context, v);
    return out;
}

void PageScript::call(const std::string& name, const std::vector<Value>& arguments) {
    Impl& s = *impl_;
    const Impl::Entry entry(s);
    Value list;
    list.kind = Value::Kind::Array;
    list.items = arguments;
    s.invoke("call", {s.string(name), s.make(list)});
}

Value PageScript::state() {
    Impl& s = *impl_;
    Value out;
    {
        const Impl::Entry entry(s);
        const JSValue v = s.call("state", {});
        int nodes = 0;
        out = s.read(v, 0, nodes);
        if (nodes > kMaxNodes) {
            s.log("the page's state is too large; part of it is not shown");
        }
        JS_FreeValue(s.context, v);
    }
    s.changed = false;
    return out;
}

void PageScript::set_state(const std::vector<std::string>& path, const Value& value) {
    Impl& s = *impl_;
    const Impl::Entry entry(s);
    Value list;
    list.kind = Value::Kind::Array;
    for (const std::string& p : path) {
        list.items.push_back(Value::of(p));
    }
    s.invoke("setState", {s.make(list), s.make(value)});
}

bool PageScript::changed() const {
    return impl_->changed;
}
bool PageScript::dead() const {
    return impl_->dead;
}
double PageScript::take_ms() {
    return std::exchange(impl_->ms, 0.0);
}
std::size_t PageScript::memory() const {
    JSMemoryUsage usage{};
    JS_ComputeMemoryUsage(impl_->runtime, &usage);
    return static_cast<std::size_t>(std::max<std::int64_t>(usage.malloc_size, 0));
}

} // namespace oe::webui
