// Spike: embed CINT, bind compiled API, run an EM4-style command script.
#include "G__ci.h"
#include "Api.h"
#include "spike_api.h"
#include <chrono>
#include <cstdio>

extern "C" void G__cpp_setup(void);

int main(int argc, char** argv)
{
	G__add_setup_func("SpikeApi", (G__incsetup)G__cpp_setup);
	if (G__init_cint("cint") == G__INIT_CINT_FAILURE) { std::puts("init failed"); return 1; }
	if (G__loadfile(argv[1]) != G__LOADFILE_SUCCESS) { std::puts("load failed"); return 1; }

	long obj = G__int(G__calc("new VcmdRapidDeployment()"));
	std::printf("object at %#lx\n", obj);

	// The engine sees the script object through its compiled base class.
	CommandScript* base = reinterpret_cast<CommandScript*>(obj);
	std::printf("compiled base view: icon='%s' setupCalls=%d\n", base->GetIcon(), base->mSetupCalls);

	GameObject caller(42), invalid(0);
	char expr[256];
	std::snprintf(expr, sizeof expr, "((VcmdRapidDeployment*)%#lx)->CheckPossible((GameObject*)%#lx)", obj, (long)&caller);
	std::printf("CheckPossible(valid)   -> %ld\n", G__int(G__calc(expr)));
	std::snprintf(expr, sizeof expr, "((VcmdRapidDeployment*)%#lx)->CheckPossible((GameObject*)%#lx)", obj, (long)&invalid);
	std::printf("CheckPossible(invalid) -> %ld\n", G__int(G__calc(expr)));

	// Pre-resolved method call, the way an engine would do it every tick.
	Cint::G__ClassInfo cls("VcmdRapidDeployment");
	Cint::G__CallFunc call;
	long offset = 0;
	call.SetFuncProto(&cls, "CheckPossible", "GameObject*", &offset);
	std::printf("method resolved: %s\n", call.IsValid() ? "yes" : "no");
	G__setglobalcomp(0);
	auto t0 = std::chrono::steady_clock::now();
	const int N = 100000;
	long sum = 0;
	for (int i = 0; i < N; ++i) {
		call.ResetArg();
		call.SetArg((long)&invalid);   // invalid caller: no logging inside the loop
		sum += call.ExecInt((void*)(obj + offset));
	}
	auto us = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count();
	std::printf("%d pre-resolved calls: %.2f us/call (sum %ld)\n", N, double(us) / N, sum);
	return 0;
}
