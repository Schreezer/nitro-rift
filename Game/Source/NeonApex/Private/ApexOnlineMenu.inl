// Part of ApexMenuWidgets.cpp. Use the same selectable rows as the offline menu.
class SApexOnlineScreen final : public SApexMenuScreen
{
public:
	SLATE_BEGIN_ARGS(SApexOnlineScreen) : _Root(nullptr) {}
		SLATE_ARGUMENT(SApexMenuRoot*, Root)
	SLATE_END_ARGS()

	void Construct(const FArguments& Args)
	{
		Root = Args._Root;
		Hints = { { LOCTEXT("DuelKeys", "ARROWS"), LOCTEXT("DuelPad", "D-PAD"), LOCTEXT("ActSelect2", "SELECT") },
			{ LOCTEXT("KeyOk", "ENTER"), LOCTEXT("PadOk", "A"), LOCTEXT("ActConfirm", "CONFIRM") },
			{ LOCTEXT("KeyBack", "ESC"), LOCTEXT("PadBack", "B"), LOCTEXT("ActBack", "BACK") } };
		const FText Modes[] = { LOCTEXT("DuelQuick", "QUICK MATCH"), LOCTEXT("DuelCreate", "CREATE ROOM"), LOCTEXT("DuelJoin", "JOIN ROOM") };
		const FText Subs[] = { LOCTEXT("DuelQuickSub", "FIND A RIVAL"), LOCTEXT("DuelCreateSub", "INVITE A FRIEND"), LOCTEXT("DuelJoinSub", "ENTER A CODE") };
		TSharedRef<SVerticalBox> Options = SNew(SVerticalBox);
		for (int32 I = 0; I < 3; ++I)
		{
			Options->AddSlot().AutoHeight().Padding(0.f, 6.f)
			[
				MakeRow(I, SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
					[ SNew(STextBlock).Text(Modes[I]).Font(ApexUI::Font(EApexFont::Display, 42)).ColorAndOpacity_Lambda([this,I]() { return RowText(I); }) ]
					+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
					[ SNew(STextBlock).Text(Subs[I]).Font(ApexUI::FontEx(EApexFont::Bold, 20, 80)).ColorAndOpacity(SC(ApexUI::Cyan)) ],
					PLATFORM_IOS ? 144.f : 94.f)
			];
		}

		TSharedRef<SVerticalBox> Keypad = SNew(SVerticalBox);
		for (int32 Row = 0; Row < 3; ++Row)
		{
			TSharedRef<SHorizontalBox> Keys = SNew(SHorizontalBox);
			for (int32 Col = 0; Col < 4; ++Col)
			{
				const int32 I = Row * 4 + Col;
				const FText Label = I == 10 ? LOCTEXT("DuelErase", "DEL") : I == 11 ? LOCTEXT("DuelGo", "JOIN")
					: FText::AsNumber((I + 1) % 10);
				Keys->AddSlot().FillWidth(1.f).Padding(5.f)
				[
					MakeRow(I, SNew(STextBlock).Text(Label).Justification(ETextJustify::Center)
						.Font(ApexUI::Font(EApexFont::Display, 40))
						.ColorAndOpacity_Lambda([this,I]()
						{
							if (I != 11) { return RowText(I); }
							return SC(Digits.Len() == 8 ? ApexUI::Cyan : ApexUI::TextFaint);
						}), PLATFORM_IOS ? 148.f : 88.f)
				];
			}
			Keypad->AddSlot().AutoHeight()[ Keys ];
		}

		ChildSlot
		[
			SNew(SOverlay)
			+ SOverlay::Slot().HAlign(HAlign_Left).VAlign(VAlign_Center).Padding(FMargin(96.f, 0.f, 0.f, 40.f))
			[
				SNew(SBox).WidthOverride(850.f)
				[
					SNew(SBorder).BorderImage(ApexUI::PanelBrush()).Padding(36.f)
					[
						SNew(SVerticalBox)
						+ SVerticalBox::Slot().AutoHeight()
						[ MakeHeader(LOCTEXT("DuelType", "ONLINE   /   1V1"), LOCTEXT("DuelTrack", "NEON HARBOR")) ]
						+ SVerticalBox::Slot().AutoHeight().Padding(0.f, 4.f, 0.f, 24.f)
						[
							SNew(STextBlock).Text(LOCTEXT("DuelRules", "1 LAP    /    SPARROW RS    /    NO CONTACT"))
							.Font(ApexUI::FontEx(EApexFont::Bold, 22, 75)).ColorAndOpacity(SC(ApexUI::Cyan))
						]
						+ SVerticalBox::Slot().AutoHeight()
						[
							SAssignNew(Pages, SWidgetSwitcher)
							+ SWidgetSwitcher::Slot() [ Options ]
							+ SWidgetSwitcher::Slot()
							[
								SNew(SVerticalBox)
								+ SVerticalBox::Slot().AutoHeight()
								[
									SNew(STextBlock).Text_Lambda([this]() { return DisplayCode(Digits); })
									.Justification(ETextJustify::Center).Font(ApexUI::FontEx(EApexFont::Display, 62, 150))
									.ColorAndOpacity(SC(ApexUI::White))
								]
								+ SVerticalBox::Slot().AutoHeight()[ Keypad ]
							]
							+ SWidgetSwitcher::Slot()
							[
								SNew(SVerticalBox)
								+ SVerticalBox::Slot().AutoHeight().Padding(0.f, 12.f)
								[
									SNew(STextBlock).Text_Lambda([this]()
									{
										if (Failed()) { return LOCTEXT("DuelUnavailable", "UNABLE TO RACE"); }
										return Mode == 0 ? LOCTEXT("DuelFinding", "QUICK MATCH") : LOCTEXT("DuelCode", "ROOM CODE");
									}).Font(ApexUI::Font(EApexFont::Bold, 24)).ColorAndOpacity(SC(ApexUI::Magenta))
								]
								+ SVerticalBox::Slot().AutoHeight()
								[
									SNew(STextBlock).Visibility_Lambda([this]() { return Mode && !Failed() ? EVisibility::HitTestInvisible : EVisibility::Collapsed; })
									.Text_Lambda([this]() { return DisplayCode(Net() ? Net()->Code() : FString()); })
									.Font(ApexUI::FontEx(EApexFont::Display, 74, 160)).ColorAndOpacity(SC(ApexUI::White))
								]
								+ SVerticalBox::Slot().AutoHeight().Padding(0.f, 10.f, 0.f, 30.f)
								[
									SNew(STextBlock).Text_Lambda([this]() { return Net() ? FText::FromString(Net()->Status()) : LOCTEXT("DuelOffline", "Online play is unavailable."); })
									.WrapTextAt(756.f).Font(ApexUI::Font(EApexFont::Bold, 28)).ColorAndOpacity(SC(ApexUI::White))
								]
								+ SVerticalBox::Slot().AutoHeight()
								[
									MakeRow(0, SNew(STextBlock).Text_Lambda([this]()
									{
										return !Failed() ? LOCTEXT("DuelCancel", "CANCEL") : Mode == 2 ? LOCTEXT("DuelEdit", "EDIT CODE") : LOCTEXT("DuelRetry", "TRY AGAIN");
									}).Font(ApexUI::Font(EApexFont::Display, 40)).ColorAndOpacity(SC(ApexUI::White)), PLATFORM_IOS ? 144.f : 94.f)
								]
							]
						]
					]
				]
			]
		];
	}
	virtual void OnShown() override
	{
		Mode = 0;
		Digits.Reset();
		SetPage(Net() && (Net()->IsBusy() || Net()->IsFailed()) ? Waiting : Choose);
	}

	virtual bool HandleKey(const FKeyEvent& Event) override
	{
		if (Page != EnterCode) { return false; }
		const FKey& Key = Event.GetKey();
		if (Key == EKeys::BackSpace)
		{
			if (!Event.IsRepeat()) { OnRowClicked(10); }
			return true;
		}
		static const FKey Numbers[] = { EKeys::Zero,EKeys::One,EKeys::Two,EKeys::Three,EKeys::Four,EKeys::Five,EKeys::Six,EKeys::Seven,EKeys::Eight,EKeys::Nine };
		static const FKey Pad[] = { EKeys::NumPadZero,EKeys::NumPadOne,EKeys::NumPadTwo,EKeys::NumPadThree,EKeys::NumPadFour,EKeys::NumPadFive,EKeys::NumPadSix,EKeys::NumPadSeven,EKeys::NumPadEight,EKeys::NumPadNine };
		for (int32 I = 0; I < 10; ++I)
		{
			if (Key == Numbers[I] || Key == Pad[I])
			{
				if (!Event.IsRepeat()) { OnRowClicked((I + 9) % 10); }
				return true;
			}
		}
		return false;
	}

	virtual bool HandleNav(EApexNav Nav) override
	{
		switch (Nav)
		{
		case EApexNav::Back:
			Root->PlayBackSound();
			if (Page == Choose) { Root->GoTo(EApexMenuScreen::Main); }
			else { Cancel(); }
			return true;
		case EApexNav::Down: case EApexNav::Up:
			return MoveSelection((Nav == EApexNav::Up ? -1 : 1) * (Page == EnterCode ? 4 : 1));
		case EApexNav::Left: case EApexNav::Right:
			return Page == EnterCode && MoveSelection(Nav == EApexNav::Left ? -1 : 1);
		case EApexNav::Confirm: case EApexNav::Start:
			OnRowClicked(Selected);
			return true;
		default: return false;
		}
	}

private:
	enum EPage { Choose, EnterCode, Waiting };
	EPage Page = Choose;
	int32 Mode = 0;
	FString Digits;
	TSharedPtr<SWidgetSwitcher> Pages;
	FApexOnline* Net() const
	{
		UApexGameInstance* GI = Root->GetGameInstance();
		return GI ? &GI->Online() : nullptr;
	}
	bool Failed() const { return !Net() || Net()->IsFailed(); }
	static FText DisplayCode(FString Value)
	{
		while (Value.Len() < 8) { Value.AppendChar(TEXT('-')); }
		Value.InsertAt(4, TEXT(' '));
		return FText::FromString(Value);
	}
	virtual int32 GetNumRows() const override { return Page == Choose ? 3 : Page == EnterCode ? 12 : 1; }
	void SetPage(EPage Next)
	{
		Page = Next;
		Pages->SetActiveWidgetIndex(int32(Page));
		ApexMenu::PointerRests();
		SetSelected(0, false);
	}
	void Cancel()
	{
		if (Net() && Net()->IsOnlineRace()) { return; }
		if (Net()) { Net()->Leave(); }
		SetPage(Choose);
		SetSelected(Mode, false);
	}
	void Connect()
	{
		SetPage(Waiting);
		if (!Net()) { return; }
		if (Mode == 0) { Net()->Quick(); }
		else if (Mode == 1) { Net()->Create(); }
		else { Net()->Join(Digits); }
	}
	virtual void OnRowClicked(int32 Index) override
	{
		if (Net() && Net()->IsOnlineRace()) { return; } // travel queued
		if (Page == Choose)
		{
			Mode = Index;
			Root->PlayConfirmSound();
			if (Mode == 2) { Digits.Reset(); SetPage(EnterCode); }
			else { Connect(); }
		}
		else if (Page == Waiting)
		{
			if (!Failed()) { Cancel(); }
			else if (Mode == 2) { if (Net()) { Net()->Leave(); } SetPage(EnterCode); }
			else { Connect(); }
		}
		else if (Index == 10)
		{
			if (Digits.Len()) { Digits.LeftChopInline(1); }
		}
		else if (Index == 11)
		{
			if (Digits.Len() == 8) { Root->PlayConfirmSound(); Connect(); }
			else { Root->PlayErrorSound(); }
		}
		else if (Digits.Len() < 8)
		{
			Digits.AppendChar(TCHAR('0' + (Index + 1) % 10));
			Root->PlayMoveSound();
			if (Digits.Len() == 8) { SetSelected(11, false); }
		}
	}
};

// The shared race keeps running. Never expose offline restart, payouts or settings here.
class SApexDuelPanel final : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SApexDuelPanel) {}
		SLATE_ARGUMENT(FText, Title)
		SLATE_ARGUMENT(FText, Detail)
		SLATE_ARGUMENT(FText, Action)
		SLATE_EVENT(FSimpleDelegate, OnLeave)
		SLATE_EVENT(FSimpleDelegate, OnResume)
		SLATE_EVENT(FSimpleDelegate, OnReset)
	SLATE_END_ARGS()

	void Construct(const FArguments& Args)
	{
		ApexMenu::PointerRests();
		Leave = Args._OnLeave;
		Resume = Args._OnResume;
		Reset = Args._OnReset;
		const bool CanResume = Resume.IsBound();
		ChildSlot
		[
			MobileSafeMenu(SNew(SBorder).BorderImage(ApexUI::WhiteBrush())
			.BorderBackgroundColor(SC(FLinearColor(0.f, 0.004f, 0.02f, .72f)))
			.HAlign(HAlign_Center).VAlign(VAlign_Center)
			[
				SNew(SBox).WidthOverride(920.f)
				[
					SNew(SBorder).BorderImage(ApexUI::PanelBrush()).Padding(44.f)
					[
						SNew(SVerticalBox)
						+ SVerticalBox::Slot().AutoHeight()
						[ MakeKicker(LOCTEXT("DuelHeader", "ONLINE   /   NEON HARBOR   /   1V1"), ApexUI::Cyan) ]
						+ SVerticalBox::Slot().AutoHeight().Padding(0.f, 12.f)
						[
							SNew(STextBlock).Text(Args._Title).Font(ApexUI::Font(EApexFont::Display, 68))
							.ColorAndOpacity(SC(ApexUI::White)).RenderTransform(ApexUI::Skew(10.f))
						]
						+ SVerticalBox::Slot().AutoHeight()[ MakeNeonLine(140.f, 4.f, ApexUI::Magenta) ]
						+ SVerticalBox::Slot().AutoHeight().Padding(0.f, 24.f, 0.f, 32.f)
						[
							SNew(STextBlock).Text(Args._Detail).WrapTextAt(820.f)
							.Font(ApexUI::Font(EApexFont::Bold, 30)).ColorAndOpacity(SC(ApexUI::White))
						]
						+ SVerticalBox::Slot().AutoHeight()
						[
							SNew(SBox).Visibility(CanResume ? EVisibility::Visible : EVisibility::Collapsed)
							[ ActionButton(0, LOCTEXT("DuelResume", "RESUME")) ]
						]
						+ SVerticalBox::Slot().AutoHeight()
						[
							SNew(SBox).Visibility(Reset.IsBound() ? EVisibility::Visible : EVisibility::Collapsed).Padding(0.f, 10.f, 0.f, 0.f)
							[ ActionButton(1, LOCTEXT("DuelReset", "RESET CAR")) ]
						]
						+ SVerticalBox::Slot().AutoHeight().Padding(0.f, 10.f, 0.f, 0.f)
						[ ActionButton(LastIndex(), Args._Action) ]
					]
				]
			])
		];
	}

	virtual bool SupportsKeyboardFocus() const override { return true; }
	virtual FReply OnKeyDown(const FGeometry&, const FKeyEvent& Event) override
	{
		const EApexNav Nav = ApexMenu::NavFromKey(Event.GetKey());
		if (Nav == EApexNav::None) { return FReply::Unhandled(); }
		if (!Event.IsRepeat())
		{
			if (Nav == EApexNav::Up || Nav == EApexNav::Down) { Move(Nav == EApexNav::Up ? -1 : 1); }
			else if (Nav == EApexNav::Confirm) { Activate(Selected); }
			else if (Nav == EApexNav::Back || Nav == EApexNav::Start) { Activate(0); }
		}
		return FReply::Handled();
	}
	virtual FNavigationReply OnNavigation(const FGeometry&, const FNavigationEvent& Event) override
	{
		const EApexNav Nav = ApexMenu::NavFromNavigationEvent(Event);
		if (Nav == EApexNav::Up || Nav == EApexNav::Down) { Move(Nav == EApexNav::Up ? -1 : 1); }
		return FNavigationReply::Stop();
	}
	virtual void Tick(const FGeometry&, const double, const float Delta) override
	{
		Age += Delta;
		KeepFocus(SharedThis(this), FocusCheck, Delta);
	}
private:
	float Age = 0.f, FocusCheck = 0.f;
	int32 Selected = 0;
	FSimpleDelegate Resume, Leave, Reset;
	int32 LastIndex() const { return Resume.IsBound() ? (Reset.IsBound() ? 2 : 1) : 0; }
	void Move(int32 Direction) { const int32 N = LastIndex() + 1; Selected = (Selected + Direction + N) % N; }
	void Activate(int32 Index)
	{
		if (Age < .2f) { return; }
		if (Index == 0 && Resume.IsBound()) { Resume.ExecuteIfBound(); }
		else if (Index == 1 && Reset.IsBound()) { Reset.ExecuteIfBound(); }
		else { Leave.ExecuteIfBound(); }
	}
	TSharedRef<SWidget> ActionButton(int32 Index, const FText& Label)
	{
		return SNew(SButton).ButtonStyle(&ApexUI::InvisibleButtonStyle()).IsFocusable(false)
			.ContentPadding(0.f)
			.OnHovered_Lambda([this,Index]() { if (ApexMenu::PointerMoved()) { Selected = Index; } })
			.OnClicked_Lambda([this,Index]() { Activate(Index); return FReply::Handled(); })
			[
				SNew(SBox).HeightOverride(PLATFORM_IOS ? 148.f : 88.f)
				[
					SNew(SBorder).BorderImage(ApexUI::RoundedBrush()).HAlign(HAlign_Center).VAlign(VAlign_Center)
					.BorderBackgroundColor_Lambda([this,Index]() { return SC(Index == Selected ? ApexUI::Cyan : ApexUI::HudNight); })
					[
						SNew(STextBlock).Text(Label).Font(ApexUI::Font(EApexFont::Display, 38))
						.ColorAndOpacity_Lambda([this,Index]() { return SC(Index == Selected ? ApexUI::HudNight : ApexUI::White); })
					]
				]
			];
	}
};

TSharedRef<SWidget> ApexMenu::DuelPanel(const FText& Title, const FText& Detail, const FText& Action, FSimpleDelegate Leave, FSimpleDelegate Resume, FSimpleDelegate Reset)
{
	return SNew(SApexDuelPanel).Title(Title).Detail(Detail).Action(Action).OnLeave(Leave).OnResume(Resume).OnReset(Reset);
}
