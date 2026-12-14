// The engine classes that script objects derive from. The original preprocessor gives
// every `object Name : Base` the constructor call Base("CLASS_Name", "Name"); the base
// part tells the host that the object exists.
#include "host_hooks.hpp"
#include "legacy_api.hpp"

namespace oe::legacy_api {

CommandScript::CommandScript(const char* class_name, const char* object_name)
{
    oe::script::detail::script_object_constructed(this, "CommandScript", class_name, object_name);
}

CommandScript::~CommandScript() { oe::script::detail::script_object_destroyed(this); }

MissionScript::MissionScript(const char* class_name, const char* object_name)
{
    oe::script::detail::script_object_constructed(this, "MissionScript", class_name, object_name);
}

MissionScript::~MissionScript() { oe::script::detail::script_object_destroyed(this); }

EditorScript::EditorScript(const char* class_name, const char* object_name)
{
    oe::script::detail::script_object_constructed(this, "EditorScript", class_name, object_name);
}

EditorScript::~EditorScript() { oe::script::detail::script_object_destroyed(this); }

} // namespace oe::legacy_api
