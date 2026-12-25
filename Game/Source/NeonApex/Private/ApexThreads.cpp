#include "ApexThreads.h"
#include "ApexTypes.h"

#if PLATFORM_MAC

#include "HAL/IConsoleManager.h"
#include "Misc/App.h"
#include "Misc/CommandLine.h"

#include "Mac/MacSystemIncludes.h"

THIRD_PARTY_INCLUDES_START
#include <mach/mach.h>
#include <mach/thread_info.h>
#include <pthread.h>
THIRD_PARTY_INCLUDES_END

namespace
{
	TAutoConsoleVariable<int32> CVarThreadPriority(TEXT("apex.Video.ThreadPriority"), 1,
		TEXT("1: while the game has the focus, the threads a frame waits for run at a fixed priority above other programs' work. 0: the engine's own time-shared priorities."));

	struct FRule
	{
		const char* Name;     // start of the thread's name
		int32 Fixed;          // SCHED_RR priority while the game is in front (Apple's advice for a game's render threads: 45)
	};
	// In the order a frame goes through them, the late stages first in line. Window server, audio and input are far above these.
	constexpr FRule GRules[] = {
		{ "RHISubmission", 47 },
		{ "RHIInterrupt", 47 },
		{ "AudioMixerRender", 47 },
		{ "RenderThread", 46 },
		{ "RHIThread", 46 },
		{ "GameThread", 45 },
		{ "Foreground Worker", 45 },
		{ "Background Worker", 41 },      // they take foreground tasks too when the others are busy
		{ "BackgroundThreadPool", 40 },   // the game thread waits for the texture streamer's sums here
		{ "Trace", 44 },                  // measuring runs: every thread stops when this one falls behind
	};

	int32 Shared[UE_ARRAY_COUNT(GRules)] = {};   // what the engine had given them, to go back to
	int32 Raised = -1;            // -1 nothing done yet
	double NextLook = 0.0;

	/** Finds the threads by name (new workers come and go) and gives each its place. Returns how many were changed. */
	int32 Apply(bool bFixed)
	{
		thread_act_array_t List = nullptr;
		mach_msg_type_number_t Num = 0;
		if (task_threads(mach_task_self(), &List, &Num) != KERN_SUCCESS)
		{
			return 0;
		}
		int32 Changed = 0;
		for (mach_msg_type_number_t i = 0; i < Num; ++i)
		{
			thread_extended_info_data_t Info;
			mach_msg_type_number_t Count = THREAD_EXTENDED_INFO_COUNT;
			if (thread_info(List[i], THREAD_EXTENDED_INFO, reinterpret_cast<thread_info_t>(&Info), &Count) == KERN_SUCCESS && Info.pth_name[0])
			{
				for (int32 r = 0; r < UE_ARRAY_COUNT(GRules); ++r)
				{
					const FRule& Rule = GRules[r];
					if (FCStringAnsi::Strncmp(Info.pth_name, Rule.Name, FCStringAnsi::Strlen(Rule.Name)) != 0)
					{
						continue;
					}
					const bool bIsFixed = Info.pth_policy == POLICY_RR || Info.pth_policy == POLICY_FIFO;
					if (bFixed && !bIsFixed && Shared[r] == 0)
					{
						Shared[r] = Info.pth_priority;
						UE_LOG(LogApex, Log, TEXT("ApexThreads: %s was at %d (now %d), goes to %d"), ANSI_TO_TCHAR(Info.pth_name), Info.pth_priority, Info.pth_curpri, Rule.Fixed);
					}
					const int32 Policy = bFixed ? SCHED_RR : SCHED_OTHER;
					const int32 Priority = bFixed ? Rule.Fixed : FMath::Max(Shared[r], 20);
					if (bIsFixed != bFixed || (bFixed && Info.pth_priority != Priority))
					{
						if (pthread_t Thread = pthread_from_mach_thread_np(List[i]))
						{
							sched_param Param;
							FMemory::Memzero(Param);
							Param.sched_priority = Priority;
							Changed += pthread_setschedparam(Thread, Policy, &Param) == 0 ? 1 : 0;
						}
					}
					break;
				}
			}
			mach_port_deallocate(mach_task_self(), List[i]);
		}
		vm_deallocate(mach_task_self(), reinterpret_cast<vm_address_t>(List), Num * sizeof(thread_act_t));
		return Changed;
	}
}

void ApexThreads::Startup()
{
	static id Activity = nil;
	if (!Activity && !GIsEditor)
	{
		Activity = [[[NSProcessInfo processInfo] beginActivityWithOptions:(NSActivityUserInitiatedAllowingIdleSystemSleep | NSActivityLatencyCritical) reason:@"Race in progress"] retain];
	}
}

void ApexThreads::Tick()
{
	if (GIsEditor)
	{
		return;
	}
	// Scripted runs never have the focus and measure what a player gets.
	static const bool bScripted = FCString::Stristr(FCommandLine::Get(), TEXT("-Apex")) != nullptr;
	const int32 Wanted = CVarThreadPriority.GetValueOnGameThread() != 0 && (bScripted || FApp::HasFocus()) ? 1 : 0;
	const double Now = FPlatformTime::Seconds();
	if (Wanted == Raised && Now < NextLook)
	{
		return;
	}
	if (Wanted == 0 && Raised <= 0)
	{
		Raised = 0;
		NextLook = Now + 2.0;
		return;   // never raised: the engine's own settings are untouched
	}
	// The engine raises a background worker for every foreground task it lends a hand with and lowers it again afterwards, which put
	// the thread to sleep on the spot (up to 78 ms) and would undo what is set here.
	static IConsoleVariable* PerTask = IConsoleManager::Get().FindConsoleVariable(TEXT("TaskGraph.UseDynamicPrioritization"));
	if (PerTask && Wanted != Raised)
	{
		PerTask->Set(Wanted != 0 ? 0 : 1, ECVF_SetByConsole);
	}
	const int32 Changed = Apply(Wanted != 0);
	if (Changed > 0 && Wanted != Raised)
	{
		UE_LOG(LogApex, Display, TEXT("ApexThreads: %d threads %s"), Changed, Wanted ? TEXT("at a fixed priority") : TEXT("back to time sharing"));
	}
	Raised = Wanted;
	NextLook = Now + 2.0;
}

#else

void ApexThreads::Startup() {}
void ApexThreads::Tick() {}

#endif
