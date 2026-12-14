#pragma once
// Internal: what the hand-written legacy API implementations (src/api/) need from the
// host. Free of CINT.

#include "oe/script/legacy_host.hpp"

#include <string>

namespace oe::script::detail {

// Called by the constructors and destructors of CommandScript, MissionScript and
// EditorScript: the base part of a script object (`object Name : Base`) comes and goes.
void script_object_constructed(void* base_object, const char* base, const char* class_name,
                               const char* object_name);
void script_object_destroyed(void* base_object);

// Output of System::Print/Log/Error/LogFile, attributed to the running script.
void script_output(ScriptMessage::Severity severity, std::string text);

} // namespace oe::script::detail
