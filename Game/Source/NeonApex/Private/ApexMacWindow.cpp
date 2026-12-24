#include "ApexMacWindow.h"

#include "ApexTypes.h"

#if PLATFORM_MAC

#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/ScopeLock.h"

#include "Mac/MacSystemIncludes.h"

THIRD_PARTY_INCLUDES_START
#include <QuartzCore/CAMetalLayer.h>
#include <Metal/Metal.h>
#include <objc/message.h>
#include <objc/runtime.h>
THIRD_PARTY_INCLUDES_END

namespace
{
	constexpr int32 GMaxTries = 3;
	constexpr double GCheckSeconds = 2.5;    // the full-screen animation takes about one

	IMP GOriginalToggle = nullptr;
	int32 GTries = 0;                        // main thread only, like everything below
	int32 GIgnoreForTest = 0;                // -ApexFullScreenRefuse=<n>

	int32 ModeOf(NSWindow* Window, SEL Getter)
	{
		return reinterpret_cast<int32 (*)(id, SEL)>(objc_msgSend)(Window, Getter);
	}

	bool IsWaiting(NSWindow* Window)
	{
		return ModeOf(Window, @selector(windowMode)) != ModeOf(Window, @selector(TargetWindowMode));
	}

	/** The engine's game thread is sitting in a loop until windowMode == TargetWindowMode: get it there, one way or the other. */
	void Recover(NSWindow* Window, const TCHAR* Why)
	{
		if (!IsWaiting(Window))
		{
			return;
		}
		if (++GTries <= GMaxTries)
		{
			UE_LOG(LogApex, Warning, TEXT("ApexMacWindow: full screen did not happen (%s), asking again (%d)"), Why, GTries);
			[NSApp activateIgnoringOtherApps:YES];
			[Window makeKeyAndOrderFront:nil];
			[Window performSelector:@selector(toggleFullScreen:) withObject:nil];
			return;
		}
		UE_LOG(LogApex, Warning, TEXT("ApexMacWindow: macOS refuses full screen (%s): the game runs in a window"), Why);
		reinterpret_cast<void (*)(id, SEL, int32)>(objc_msgSend)(Window, @selector(setTargetWindowMode:), ModeOf(Window, @selector(windowMode)));
	}

	void ToggleFullScreen(NSWindow* Self, SEL Cmd, id Sender)
	{
		if (GIgnoreForTest > 0)
		{
			--GIgnoreForTest;
			UE_LOG(LogApex, Display, TEXT("ApexMacWindow: test, this full-screen request is ignored"));
		}
		else
		{
			reinterpret_cast<void (*)(id, SEL, id)>(GOriginalToggle)(Self, Cmd, Sender);
		}
		// A request macOS drops in silence leaves no trace: look again once the animation should be over.
		dispatch_after(dispatch_time(DISPATCH_TIME_NOW, int64_t(GCheckSeconds * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
			if (IsWaiting(Self))
			{
				Recover(Self, TEXT("no answer"));
			}
			else
			{
				GTries = 0;
			}
		});
	}

	void DidFailToEnterFullScreen(id Self, SEL, NSWindow* Window)
	{
		// The retry has to come after AppKit has finished with this one.
		NSWindow* Target = Window ? Window : (NSWindow*)Self;
		dispatch_after(dispatch_time(DISPATCH_TIME_NOW, int64_t(0.5 * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{ Recover(Target, TEXT("refused by macOS")); });
	}

	FCriticalSection GPresentLock;
	TArray<double> GPresentTimes;
	bool GLogPresents = false;
	std::atomic<double> GMinimumTime{ 0.0 };
	IMP GOriginalNextDrawable = nullptr;
	std::atomic<IMP> GOriginalPresent{ nullptr };

	void PresentDrawable(id Self, SEL Cmd)
	{
		thread_local bool bInside = false;   // in case the timed version is built on this one
		const double Minimum = GMinimumTime.load();
		if (Minimum > 0.0 && !bInside)
		{
			bInside = true;
			[(id<MTLDrawable>)Self presentAfterMinimumDuration:Minimum];
			bInside = false;
			return;
		}
		reinterpret_cast<void (*)(id, SEL)>(GOriginalPresent.load())(Self, Cmd);
	}

	id NextDrawable(id Self, SEL Cmd)
	{
		id<CAMetalDrawable> Drawable = reinterpret_cast<id (*)(id, SEL)>(GOriginalNextDrawable)(Self, Cmd);
		if (Drawable && !GOriginalPresent.load())
		{
			// The drawable's class is private to the system; its public -present is what the engine calls. One thread gets here
			// first: the engine takes its first drawable alone.
			if (Method Present = class_getInstanceMethod(object_getClass(Drawable), @selector(present)))
			{
				GOriginalPresent = method_getImplementation(Present);
				method_setImplementation(Present, reinterpret_cast<IMP>(&PresentDrawable));
			}
		}
		if (!GLogPresents)
		{
			return Drawable;
		}
		[Drawable addPresentedHandler:^(id<MTLDrawable> Done)
		{
			if (Done.presentedTime > 0.0)
			{
				FScopeLock Lock(&GPresentLock);
				GPresentTimes.Add(Done.presentedTime);
			}
		}];
		return Drawable;
	}
}

void ApexMacWindow::InstallFullScreenGuard()
{
	Class Window = NSClassFromString(@"FCocoaWindow");
	if (GOriginalToggle || !Window || ![Window instancesRespondToSelector:@selector(TargetWindowMode)] || ![Window instancesRespondToSelector:@selector(setTargetWindowMode:)]
		|| ![Window instancesRespondToSelector:@selector(windowMode)])
	{
		UE_LOG(LogApex, Display, TEXT("ApexMacWindow: no full-screen guard (%s)"), GOriginalToggle ? TEXT("already there") : TEXT("unknown window class"));
		return;
	}
	FParse::Value(FCommandLine::Get(), TEXT("ApexFullScreenRefuse="), GIgnoreForTest);
	Method Toggle = class_getInstanceMethod(Window, @selector(toggleFullScreen:));
	GOriginalToggle = method_getImplementation(Toggle);
	// class_replaceMethod: only FCocoaWindow's own method, never NSWindow's.
	class_replaceMethod(Window, @selector(toggleFullScreen:), reinterpret_cast<IMP>(&ToggleFullScreen), method_getTypeEncoding(Toggle));
	class_addMethod(Window, @selector(windowDidFailToEnterFullScreen:), reinterpret_cast<IMP>(&DidFailToEnterFullScreen), "v@:@");
}

void ApexMacWindow::LogWindows()
{
	dispatch_async(dispatch_get_main_queue(), ^{
		for (NSWindow* Window in [NSApp windows])
		{
			if ([Window respondsToSelector:@selector(TargetWindowMode)])
			{
				UE_LOG(LogApex, Display, TEXT("ApexMacWindow: %s, mode %d (target %d), %.0fx%.0f points, native full screen %d, active %d"), *FString(NSStringFromClass([Window class])),
					ModeOf(Window, @selector(windowMode)), ModeOf(Window, @selector(TargetWindowMode)), Window.frame.size.width, Window.frame.size.height,
					(Window.styleMask & NSWindowStyleMaskFullScreen) != 0 ? 1 : 0, NSApp.active ? 1 : 0);
			}
		}
	});
}

namespace
{
	void HookDrawables()
	{
		if (Method Next = class_getInstanceMethod([CAMetalLayer class], @selector(nextDrawable)); Next && !GOriginalNextDrawable)
		{
			GOriginalNextDrawable = method_getImplementation(Next);
			method_setImplementation(Next, reinterpret_cast<IMP>(&NextDrawable));
		}
	}
}

void ApexMacWindow::SetMinimumPictureTime(double Seconds)
{
	if (Seconds > 0.0)
	{
		HookDrawables();
	}
	GMinimumTime = Seconds;
}

void ApexMacWindow::InstallPresentLog()
{
	GLogPresents = true;
	HookDrawables();
}

void ApexMacWindow::DrainPresentTimes(TArray<double>& Out)
{
	FScopeLock Lock(&GPresentLock);
	Out = MoveTemp(GPresentTimes);
	GPresentTimes.Reset();
}

#else

void ApexMacWindow::InstallFullScreenGuard() {}
void ApexMacWindow::LogWindows() {}
void ApexMacWindow::SetMinimumPictureTime(double) {}
void ApexMacWindow::InstallPresentLog() {}
void ApexMacWindow::DrainPresentTimes(TArray<double>& Out) { Out.Reset(); }

#endif
