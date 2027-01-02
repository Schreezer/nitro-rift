// Included alongside the other SApexMenuScreen implementations.
class SApexCareerScreen final : public SApexMenuScreen
{
public:
	SLATE_BEGIN_ARGS(SApexCareerScreen) : _Root(nullptr) {}
		SLATE_ARGUMENT(SApexMenuRoot*, Root)
	SLATE_END_ARGS()

	void Construct(const FArguments& Args)
	{
		Root = Args._Root;
		Hints = { { LOCTEXT("TourRows", "UP / DOWN"), LOCTEXT("TourPadRows", "↑ ↓"), LOCTEXT("TourSelect", "SELECT") },
			{ LOCTEXT("TourLR", "LEFT / RIGHT"), LOCTEXT("TourPadLR", "← →"), LOCTEXT("TourChange", "CHANGE") },
			{ LOCTEXT("TourConfirm", "ENTER"), LOCTEXT("TourPadConfirm", "A"), LOCTEXT("TourAccept", "CONFIRM") } };

		TSharedRef<SVerticalBox> Rows = SNew(SVerticalBox);
		for (int32 i = 0; i < NumRows; ++i)
		{
			TSharedRef<SWidget> Content = SNew(STextBlock)
				.Text_Lambda([this, i]() { return RowLabels[i]; })
				.Font(ApexUI::Font(EApexFont::Bold, i == Launch ? 26 : 21))
				.ColorAndOpacity_Lambda([this, i]() { return i == Launch ? SC(ApexUI::Cyan) : RowText(i); });
			if (i == Stage || i == Ride)
			{
				Content = MakeSelectorContent(i, i == Stage ? LOCTEXT("TourEvent", "EVENT") : LOCTEXT("TourCar", "RIDE"),
					TAttribute<FText>::CreateLambda([this, i]() { return RowLabels[i]; }),
					[this](int32 Dir) { Step(Dir); }, PLATFORM_IOS ? 350.f : 418.f, PLATFORM_IOS ? 38.f : 14.f);
			}
			Rows->AddSlot().AutoHeight().Padding(FMargin(0, 3))[ MakeRow(i, Content, PLATFORM_IOS ? 82.f : 73.f) ];
		}

		ChildSlot
		[
			SNew(SOverlay)
			+ SOverlay::Slot().HAlign(HAlign_Left).VAlign(VAlign_Center).Padding(FMargin(84.f, 0.f, 0.f, PLATFORM_IOS ? 128.f : 30.f))
			[
				SNew(SBox).WidthOverride(760.f)
				[
					SNew(SBorder).BorderImage(ApexUI::PanelBrush()).Padding(FMargin(28, 20))
					[
						SNew(SVerticalBox)
						+ SVerticalBox::Slot().AutoHeight()
						[ SNew(STextBlock).Text_Lambda([this]() { return Chapter; }).Font(ApexUI::Font(EApexFont::Bold, 20)).ColorAndOpacity(ApexUI::Magenta) ]
						+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0, 5))
						[ SNew(STextBlock).Text_Lambda([this]() { return Heading; }).Font(ApexUI::Font(EApexFont::Display, 44)).ColorAndOpacity(ApexUI::White) ]
						+ SVerticalBox::Slot().AutoHeight()
						[ SNew(STextBlock).Text_Lambda([this]() { return Route; }).Font(ApexUI::Font(EApexFont::Bold, 20)).ColorAndOpacity(ApexUI::TextDim) ]
						+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0, 12))
						[ SNew(STextBlock).Text_Lambda([this]() { return Goals; }).Font(ApexUI::Font(EApexFont::Bold, 21)).ColorAndOpacity(ApexUI::Gold) ]
						+ SVerticalBox::Slot().AutoHeight()[ Rows ]
						+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0, 8))
						[ SNew(STextBlock).Text_Lambda([this]() { return Status; }).Font(ApexUI::Font(EApexFont::Bold, 19)).ColorAndOpacity(ApexUI::Cyan) ]
					]
				]
			]
			+ SOverlay::Slot().HAlign(HAlign_Right).VAlign(VAlign_Bottom).Padding(FMargin(0, 0, 90, 128))
			[
				SNew(SBox).WidthOverride(790.f)
				[
					SNew(SBorder).BorderImage(ApexUI::PanelBrush()).Padding(FMargin(26, 20))
					[
						SNew(SVerticalBox)
						+ SVerticalBox::Slot().AutoHeight()[ MakeKicker(LOCTEXT("TourCoach", "DRIVING SCHOOL"), ApexUI::Cyan) ]
						+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0, 8))
						[ SNew(STextBlock).Text_Lambda([this]() { return Lesson(); }).WrapTextAt(728.f)
						  .Font(ApexUI::Font(EApexFont::Bold, 23)).ColorAndOpacity(ApexUI::White) ]
						+ SVerticalBox::Slot().AutoHeight()
						[ SNew(STextBlock).Text_Lambda([this]() { return Prize; }).Font(ApexUI::Font(EApexFont::Bold, 19)).ColorAndOpacity(ApexUI::Gold) ]
					]
				]
			]
		];
	}

	void OnShown() override
	{
		Selected = Launch;
		const UApexGameInstance* GI = Root->GetGameInstance();
		if (Root->GetPreviousScreen() != EApexMenuScreen::Garage)
		{
			Index = GI ? FMath::Min(GI->GetCampaignClears(), ApexCareer::Count - 1) : 0;
		}
		Refresh();
	}

	bool HandleNav(EApexNav Nav) override
	{
		if (Root->IsLaunching()) { return true; }
		switch (Nav)
		{
		case EApexNav::Up: return MoveSelection(-1);
		case EApexNav::Down: return MoveSelection(1);
		case EApexNav::Left: Step(-1); return true;
		case EApexNav::Right: Step(1); return true;
		case EApexNav::Back: Root->PlayBackSound(); Root->GoTo(EApexMenuScreen::Main); return true;
		case EApexNav::Start: Activate(Launch); return true;
		case EApexNav::Confirm: Activate(Selected); return true;
		default: return false;
		}
	}

private:
	enum { Launch, Stage, Ride, EngineRow, GripRow, BoostRow, Garage, NumRows };
	int32 Index = 0;
	double ArmedUntil = 0;
	FText RowLabels[NumRows], Chapter, Heading, Route, Goals, Status, Prize;
	int32 GetNumRows() const override { return NumRows; }
	void OnSelectionChanged() override { Refresh(); }

	void Step(int32 Dir)
	{
		UApexGameInstance* GI = Root->GetGameInstance();
		if (!GI || Root->IsLaunching()) { return; }
		if (Selected == Ride)
		{
			const int32 N = ApexCatalog::GetCars().Num();
			int32 Next = GI->GetSelectedCarIndex();
			for (int32 i = 0; i < N; ++i)
			{
				Next = (Next + Dir + N) % N;
				if (GI->IsCarOwned(Next)) { GI->SelectCar(Next); break; }
			}
			Root->PreviewSelectedCar();
		}
		else if (Selected == Stage || Selected == Launch)
		{
			Index = (Index + Dir + ApexCareer::Count) % ApexCareer::Count;
		}
		else { return; }
		Root->PlayMoveSound();
		Refresh();
	}

	void Activate(int32 Row)
	{
		UApexGameInstance* GI = Root->GetGameInstance();
		if (!GI || Root->IsLaunching()) { return; }
		if (Row == Garage) { Root->GoTo(EApexMenuScreen::Garage); return; }
		if (Row == Stage || Row == Ride) { Step(1); return; }
		if (Row == Launch)
		{
			if (!GI->ChooseEvent(Index)) { Root->PlayErrorSound(); return; }
			Root->PlayConfirmSound();
			Root->BeginRaceLaunch();
			return;
		}
		const auto Part = static_cast<ApexCareer::Part>(Row - EngineRow);
		const int32 Car = GI->GetSelectedCarIndex();
		const int32 Tier = GI->GetTier(Car, Part);
		const int32 Cost = ApexCareer::Cost(Tier);
		const FApexCarSpec Spec = GI->TunedCar(Car);
		if (GI->IsProfileProtected() || !Cost || (Row == GripRow && Spec.Handling >= 1.f) || (Row == BoostRow && Spec.Nitro >= 1.f)
			|| GI->GetCredits() < Cost || GI->GetCampaignClears() < ApexCareer::RequiredClears(Tier))
		{
			Root->PlayErrorSound();
			if (GI->GetCredits() < Cost) { Status = FText::FromString(FString::Printf(TEXT("EARN %d MORE CR"), Cost - GI->GetCredits())); }
			return;
		}
		if (Now() >= ArmedUntil)
		{
			ArmedUntil = Now() + 4.0;
			Status = FText::FromString(FString::Printf(TEXT("CONFIRM %d CR    /    %d CR LEFT"), Cost, GI->GetCredits() - Cost));
			Root->PlayMoveSound();
			return;
		}
		const bool bInstalled = GI->FitPart(Car, Part);
		Refresh();
		if (bInstalled) { Root->PlayConfirmSound(); Status = LOCTEXT("TourInstalled", "FITTED   /   ACTIVE IN OFFLINE RACES"); }
		else { Root->PlayErrorSound(); }
	}

	void Tick(const FGeometry&, double, float) override
	{
		if (ArmedUntil > 0 && Now() >= ArmedUntil) { Refresh(); }
	}

	FText Lesson() const
	{
		const TCHAR* Action = nullptr;
		const bool Pad = GLastInputWasPad;
		const bool Touch = PLATFORM_IOS && !Pad;
		switch (ApexCareer::Tour[Index].Target)
		{
		case ApexCareer::Skill::Score:
			Action = Index == 0 ? (Touch ? TEXT("Tap START on GO. Acceleration is automatic. Use arrows or tilt to steer and BRAKE to slow down.") :
				Pad ? TEXT("RT / R2 on GO. Steer with the left stick. Brake with LT / L2. Y / Triangle resets your car.") :
				TEXT("Press W on GO. Steer with A and D, brake with S. Press R to recover. Each overtake scores 250. Pass both rivals for 500 points.")) :
				TEXT("Chain drifts, clean laps and passes. Bank the final score by crossing the finish line.");
			break;
		case ApexCareer::Skill::Drift:
			Action = Touch ? TEXT("Above 70 km/h, hold DRIFT while steering through a bend. Release as the road straightens to bank points.") :
				Pad ? TEXT("Above 70 km/h, steer and hold RB / R1 through a turn. Release to bank the drift and build nitro.") :
				TEXT("Above 70 km/h, steer and hold SPACE into a bend. Release on the way out to bank drift points and build nitro.");
			break;
		case ApexCareer::Skill::Nitro:
			Action = Touch ? TEXT("Hold NITRO, release and tap again when TAP! flashes. A full bar triggers Shockwave instead. Both count.") :
				Pad ? TEXT("Hold LB / L1, release and tap again as the bar flashes for Perfect. Use a full bar for Shockwave. Both count.") :
				TEXT("Hold SHIFT, release and tap again when the bar flashes for Perfect. Fire a full bar for Shockwave. Both count.");
			break;
		case ApexCareer::Skill::Roll:
			Action = Touch ? TEXT("On a long jump, hold ROLL with an arrow or tilt. Complete the roll and land upright, facing forward.") :
				Pad ? TEXT("Hold the right stick sideways in the air for a full barrel roll. Land upright, facing forward to score.") :
				TEXT("Hold Q or E in the air for a full barrel roll. Land upright, facing forward to score. A sideways jump alone does not count.");
			break;
		case ApexCareer::Skill::Spin:
			Action = Touch ? TEXT("After take-off, centre your steering, then steer again without ROLL. Complete a flat spin.") :
				Pad ? TEXT("Release the left stick on take-off, then steer again in midair without the right stick to spin.") :
				TEXT("Release steering as you launch. Press A or D again in midair without SPACE to start a flat spin.");
			break;
		case ApexCareer::Skill::NearMiss: Action = TEXT("Pass close to civilian traffic without touching it. Leave an escape lane."); break;
		case ApexCareer::Skill::Takedown: Action = TEXT("Swerve into a rival's door above 80 km/h or fire a full-bar Shockwave beside the pack."); break;
		case ApexCareer::Skill::Air: Action = TEXT("Carry speed onto a big ramp. Stay airborne for over 1.2 seconds and land upright for Big Air."); break;
		case ApexCareer::Skill::Pass: Action = TEXT("Slipstream behind a rival to build speed. Pull alongside and pass cleanly to score."); break;
		}
		return FText::FromString(Action);
	}

	void Refresh()
	{
		ArmedUntil = 0;
		UApexGameInstance* GI = Root->GetGameInstance();
		if (!GI) { return; }
		const auto& Event = ApexCareer::Tour[Index];
		const int32 Mask = GI->GetEventMask(Index);
		const int32 Clears = GI->GetCampaignClears();
		const TCHAR* Names[] = { TEXT("STREET SCHOOL"), TEXT("AIR CIRCUIT"), TEXT("RIFT FINALS") };
		Chapter = FText::FromString(FString::Printf(TEXT("%s    /    %d OF %d    /    %d STARS"), Names[Index / 4], Clears, ApexCareer::Count, GI->GetCampaignStars()));
		Heading = FText::FromString(FString(UTF8_TO_TCHAR(Event.Title)).ToUpper());
		Route = FText::FromString(FString::Printf(TEXT("%s   /   %d LAP%s   /   %d RIVALS   /   %s"),
			Event.Canyon ? TEXT("CANYON") : TEXT("HARBOR"), Event.Laps, Event.Laps == 1 ? TEXT("") : TEXT("S"), Event.Rivals,
			Event.Traffic ? TEXT("TRAFFIC") : TEXT("CLEAR")));
		auto Line = [Mask](int32 Bit, int32 Pay, FString Goal)
		{
			const FString PrizeText = Mask & Bit ? TEXT("EARNED") : FString::Printf(TEXT("+%d CR"), Pay);
			return FString::Printf(TEXT("%s   %s    /    %s"), Mask & Bit ? TEXT("[x]") : TEXT("[ ]"), *Goal, *PrizeText);
		};
		Goals = FText::FromString(Line(1, Event.FirstClear, TEXT("FINISH")) + TEXT("\n") +
			Line(2, ApexCareer::PlacePay(Index), Event.Place == 1 ? FString(TEXT("WIN")) : FString::Printf(TEXT("TOP %d"), Event.Place)) + TEXT("\n") +
			Line(4, ApexCareer::SkillPay(Index), FString::Printf(TEXT("%d %s"), Event.Goal, UTF8_TO_TCHAR(ApexCareer::SkillName(Event.Target)))));
		RowLabels[Launch] = FText::FromString(Index > Clears ? FString::Printf(TEXT("LOCKED   /   FINISH EVENT %02d"), Index) :
			FString(Mask ? TEXT("REPLAY EVENT") : TEXT("START EVENT")));
		RowLabels[Stage] = FText::FromString(FString::Printf(TEXT("%02d / %02d    ·    %d STARS"), Index + 1, ApexCareer::Count, ApexCareer::Stars(Mask)));
		const int32 Car = GI->GetSelectedCarIndex();
		const FApexCarSpec Spec = GI->TunedCar(Car);
		RowLabels[Ride] = Spec.DisplayName;
		RowLabels[Garage] = LOCTEXT("TourGarage", "GARAGE    /    UNLOCK CARS + PAINT");
		for (int32 Row = EngineRow; Row <= BoostRow; ++Row)
		{
			const int32 Tier = GI->GetTier(Car, static_cast<ApexCareer::Part>(Row - EngineRow));
			const float Stat = Row == GripRow ? Spec.Handling : Spec.Nitro;
			const bool bMax = Tier >= 3 || (Row != EngineRow && Stat >= 1.f);
			const int32 Need = ApexCareer::RequiredClears(Tier);
			const FString Price = bMax ? FString(TEXT("MAX")) : Clears < Need ? FString::Printf(TEXT("NEED %d CLEARS"), Need) :
				FString::Printf(TEXT("%d CR"), ApexCareer::Cost(Tier));
			FString Detail;
			if (Row == EngineRow)
			{
				Detail = FString::Printf(TEXT("ENGINE %d   /   %.0f KM/H"), Tier, Spec.TopSpeedKmh);
				if (!bMax) { Detail += TEXT("   +5"); }
			}
			else
			{
				Detail = FString::Printf(TEXT("%s %d   /   %.0f%%"), Row == GripRow ? TEXT("GRIP") : TEXT("NITRO"), Tier, Stat * 100.f);
				if (!bMax) { Detail += FString::Printf(TEXT("   >   %.0f%%"), FMath::Min(100.f, Stat * 100.f + 5.f)); }
			}
			RowLabels[Row] = FText::FromString(Detail + TEXT("    /    ") + Price);
		}
		const int32 Final = (Index / 4) * 4 + 3;
		const int32 PrizeIndex = ApexCatalog::FindCarIndex(FName(UTF8_TO_TCHAR(ApexCareer::Tour[Final].Prize)));
		const auto& Reward = ApexCatalog::GetCar(PrizeIndex);
		const FString Earn = GI->GetEventMask(Final) ? FString(TEXT("AWARDED")) : GI->IsCarOwned(PrizeIndex)
			? FString::Printf(TEXT("%d CR INSTEAD"), Reward.Price) : Reward.DisplayName.ToString();
		const int32 Field = Event.Rivals + 1;
		const int32 Floor = ApexCareer::RacePay(ApexCareer::PositionPay(Field), Field, Event.Laps) +
			(Mask ? 0 : Event.FirstClear);
		Prize = FText::FromString(FString::Printf(TEXT("%s   /   AT LEAST %d CR\nEVENT %02d PRIZE    /    %s"),
			Mask ? TEXT("REPLAY") : TEXT("FIRST FINISH"), Floor, Final + 1, *Earn));
		const FString Notice = GI->SaveNotice();
		Status = FText::FromString(!Notice.IsEmpty() ? Notice : Clears == ApexCareer::Count ?
			TEXT("TOUR COMPLETE   /   REPLAY FOR MISSING STARS") : TEXT("FINISH TO ADVANCE   /   EXTRA STARS ARE OPTIONAL"));
		if (Selected == EngineRow && Notice.IsEmpty() && GI->GetTier(Car, ApexCareer::Part::Engine) < 3)
		{
			const auto& Stock = ApexCatalog::GetCar(Car);
			Status = FText::FromString(FString::Printf(TEXT("0-100 KM/H    %.2f S   >   %.2f S    /    +5 KM/H"),
				Spec.Accel0To100, ApexCareer::AccelTime(Stock.Accel0To100, GI->GetTier(Car, ApexCareer::Part::Engine) + 1)));
		}
		UE_LOG(LogApex, Display, TEXT("ApexTour: view=%d clears=%d stars=%d ride=%s credits=%d"), Index, Clears, GI->GetCampaignStars(), *Spec.Id.ToString(), GI->GetCredits());
	}
};
