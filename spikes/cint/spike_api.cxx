#include "spike_api.h"
#include <cstdarg>
#include <cstdio>
#include <cstring>

bool GameObject::HasCommand(const char* name) const { return std::strcmp(name, "ALARM_DUMMY") == 0; }
CommandScript::CommandScript() : mSetupCalls(0) { mIcon[0] = 0; }
CommandScript::~CommandScript() {}
void CommandScript::SetIcon(const char* icon) { std::snprintf(mIcon, sizeof mIcon, "%s", icon); mSetupCalls++; }
void CommandScript::SetCursor(const char*) { mSetupCalls++; }
const char* CommandScript::GetIcon() const { return mIcon; }

void System::Log(const char* fmt, ...)
{
	char buf[512];
	va_list ap;
	va_start(ap, fmt);
	std::vsnprintf(buf, sizeof buf, fmt, ap);
	va_end(ap);
	std::printf("[System::Log] %s\n", buf);
}

int StrCompare(const char* a, const char* b) { return std::strcmp(a, b); }
