#pragma once

#include "ApexMobileInput.h"
#include "Widgets/SCompoundWidget.h"

/** iOS-only asset-free race overlay. Slate SButtons give independent pointer capture and release
 * across fingers; each forwards to the same input state the player controller already uses. */
class SApexMobileControls final : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SApexMobileControls) {}
	SLATE_END_ARGS()
	void Construct(const FArguments& InArgs);
	void Clear() { State.Clear(); }
	ApexMobile::Inputs Read(ApexMobile::Inputs Physical) { return State.Read(Physical); }
	bool Consume(ApexMobile::Control C) { return State.Consume(C); }

private:
	TSharedRef<SWidget> MakeButton(ApexMobile::Control Control, const FText& Label, bool bSmall = false);
	ApexMobile::State State;
};
