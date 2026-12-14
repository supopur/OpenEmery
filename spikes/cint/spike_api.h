// Stub of a few EM4 script API types, compiled into the host.
#ifndef SPIKE_API_H
#define SPIKE_API_H

class GameObject
{
public:
	GameObject(int id = 0) : mID(id) {}
	int GetID() const { return mID; }
	bool IsValid() const { return mID != 0; }
	bool HasCommand(const char* name) const;
private:
	int mID;
};

class CommandScript
{
public:
	CommandScript();
	virtual ~CommandScript();
	void SetIcon(const char* icon);
	void SetCursor(const char* cursor);
	const char* GetIcon() const;
	int mSetupCalls;
private:
	char mIcon[64];
};

namespace System
{
	void Log(const char* fmt, ...);
}

int StrCompare(const char* a, const char* b);
#endif
