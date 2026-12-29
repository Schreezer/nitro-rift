#include "ApexMobileControls.h"
#include "ApexUIStyle.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SOverlay.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SSafeZone.h"
#include "Widgets/Text/STextBlock.h"

#define LOCTEXT_NAMESPACE "ApexMobileControls"

void SApexMobileControls::Construct(const FArguments& InArgs)
{
	using C = ApexMobile::Control;
	ChildSlot
	[
		SNew(SSafeZone).IsTitleSafe(true)
		[
			SNew(SOverlay).Visibility(EVisibility::SelfHitTestInvisible)
			+ SOverlay::Slot().HAlign(HAlign_Left).VAlign(VAlign_Bottom).Padding(FMargin(12.f, 0.f, 0.f, 12.f))
			[
				SNew(SVerticalBox).Visibility(EVisibility::SelfHitTestInvisible)
				+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 0.f, 0.f, 10.f))
				[
					SNew(SHorizontalBox).Visibility(EVisibility::SelfHitTestInvisible)
					+ SHorizontalBox::Slot().AutoWidth().Padding(FMargin(0.f, 0.f, 6.f, 0.f)) [ MakeButton(C::Pause, LOCTEXT("Pause", "II"), true) ]
					+ SHorizontalBox::Slot().AutoWidth().Padding(FMargin(0.f, 0.f, 6.f, 0.f)) [ MakeButton(C::Camera, LOCTEXT("Camera", "CAM"), true) ]
					+ SHorizontalBox::Slot().AutoWidth() [ MakeButton(C::Reset, LOCTEXT("Reset", "RESET"), true) ]
				]
				+ SVerticalBox::Slot().AutoHeight()
				[
					SNew(SHorizontalBox).Visibility(EVisibility::SelfHitTestInvisible)
					+ SHorizontalBox::Slot().AutoWidth().Padding(FMargin(0.f, 0.f, 8.f, 0.f)) [ MakeButton(C::Left, LOCTEXT("Left", "<")) ]
					+ SHorizontalBox::Slot().AutoWidth() [ MakeButton(C::Right, LOCTEXT("Right", ">")) ]
				]
			]
			+ SOverlay::Slot().HAlign(HAlign_Right).VAlign(VAlign_Bottom).Padding(FMargin(0.f, 0.f, 12.f, 12.f))
			[
				SNew(SVerticalBox).Visibility(EVisibility::SelfHitTestInvisible)
				+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 0.f, 0.f, 8.f))
				[
					SNew(SHorizontalBox).Visibility(EVisibility::SelfHitTestInvisible)
					+ SHorizontalBox::Slot().AutoWidth().Padding(FMargin(0.f, 0.f, 8.f, 0.f)) [ MakeButton(C::Drift, LOCTEXT("Drift", "DRIFT\nROLL")) ]
					+ SHorizontalBox::Slot().AutoWidth() [ MakeButton(C::Nitro, LOCTEXT("Nitro", "NITRO")) ]
				]
				+ SVerticalBox::Slot().AutoHeight()
				[
					SNew(SHorizontalBox).Visibility(EVisibility::SelfHitTestInvisible)
					+ SHorizontalBox::Slot().AutoWidth().Padding(FMargin(0.f, 0.f, 8.f, 0.f)) [ MakeButton(C::Brake, LOCTEXT("Brake", "BRAKE")) ]
					+ SHorizontalBox::Slot().AutoWidth() [ MakeButton(C::Gas, LOCTEXT("Gas", "GAS")) ]
				]
			]
		]
	];
}

TSharedRef<SWidget> SApexMobileControls::MakeButton(ApexMobile::Control Control, const FText& Label, bool bSmall)
{
	const float Size = bSmall ? 50.f : 66.f;
	return SNew(SBox).WidthOverride(Size).HeightOverride(Size)
	[
		SNew(SButton)
		.ButtonStyle(&ApexUI::InvisibleButtonStyle())
		.IsFocusable(false)
		.ContentPadding(FMargin(0.f))
		.TouchMethod(EButtonTouchMethod::DownAndUp)
		.OnPressed_Lambda([this, Control]() { State.Press(Control); })
		.OnReleased_Lambda([this, Control]() { State.Release(Control); })
		.OnClicked_Lambda([this, Control]() { State.Click(Control); return FReply::Handled(); })
		[
			SNew(SBorder)
			.BorderImage(ApexUI::SmallRoundedBrush())
			.BorderBackgroundColor_Lambda([this, Control]()
			{
				return FSlateColor(State.IsHeld(Control) ? ApexUI::Cyan : FLinearColor(0.01f, 0.025f, 0.065f, 0.78f));
			})
			.HAlign(HAlign_Center).VAlign(VAlign_Center)
			[
				SNew(STextBlock).Text(Label).Justification(ETextJustify::Center)
				.Font(ApexUI::Font(EApexFont::Bold, bSmall ? 11 : 14))
				.ColorAndOpacity_Lambda([this, Control]()
				{
					return FSlateColor(State.IsHeld(Control) ? FLinearColor(0.005f, 0.01f, 0.025f, 1.f) : FLinearColor::White);
				})
			]
		]
	];
}

#undef LOCTEXT_NAMESPACE
