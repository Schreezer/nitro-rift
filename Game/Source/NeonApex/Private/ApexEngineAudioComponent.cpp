#include "ApexEngineAudioComponent.h"
#include "ApexVehicle.h"
#include "ApexGameInstance.h"
#include "ApexSfx.h"
#include "Components/BoxComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Camera/PlayerCameraManager.h"
#include "Engine/World.h"
#include "Kismet/GameplayStatics.h"
#include "Sound/SoundAttenuation.h"
#include "GameFramework/Actor.h"
#include "HAL/PlatformTime.h"

// @portable-begin
// =============================================================================================
// Engine profiles. Original voicings; each car id picks one (see PickProfile).
// =============================================================================================

namespace ApexEngineProfiles
{
	//                       Name           Idle   Red    FO   Cyl Gears Step  Unev  Half  PW    F1    F2    Q    Bright BrLoad Rasp  Drive Mech  Turbo Super Bov   Flut  Pops  Elec  Level
	static const FApexEngineProfile Table[Num] = {
		/* Rally4      */ { "rally4",      950.f, 8200.f, 2.f, 4,  6, 0.74f, 0.10f, 0.15f, 0.26f, 430.f, 1650.f, 3.0f, 900.f,  3600.f, 0.40f, 1.7f, 0.35f, 0.9f, 0.0f, 0.9f, 0.85f, 0.9f, 0.f, 0.95f },
		/* MuscleV8    */ { "muscle_v8",   700.f, 6600.f, 4.f, 8,  5, 0.72f, 0.42f, 0.55f, 0.40f, 150.f, 700.f,  2.2f, 450.f,  2300.f, 0.10f, 2.3f, 0.12f, 0.0f, 0.0f, 0.0f, 0.0f,  1.0f, 0.f, 1.05f },
		/* Flat6       */ { "flat6",       900.f, 8900.f, 3.f, 6,  6, 0.75f, 0.14f, 0.25f, 0.32f, 310.f, 1350.f, 2.6f, 800.f,  3800.f, 0.25f, 1.8f, 0.30f, 0.0f, 0.0f, 0.0f, 0.0f,  0.5f, 0.f, 1.0f },
		/* TurboDrift4 */ { "turbo_drift4",1000.f, 8500.f, 2.f, 4,  6, 0.73f, 0.16f, 0.2f,  0.24f, 380.f, 1500.f, 2.8f, 850.f,  3400.f, 0.45f, 1.9f, 0.30f, 1.0f, 0.0f, 1.0f, 1.0f,  1.0f, 0.f, 0.95f },
		/* V10         */ { "v10",         1000.f, 9200.f, 5.f, 10, 7, 0.78f, 0.10f, 0.2f,  0.30f, 340.f, 1900.f, 3.0f, 1100.f, 4600.f, 0.30f, 1.9f, 0.35f, 0.0f, 0.0f, 0.0f, 0.0f,  0.6f, 0.f, 0.95f },
		/* V12GT       */ { "v12_gt",      800.f, 8000.f, 6.f, 12, 7, 0.78f, 0.06f, 0.2f,  0.35f, 280.f, 1250.f, 2.4f, 900.f,  3500.f, 0.15f, 1.6f, 0.25f, 0.0f, 0.0f, 0.0f, 0.0f,  0.4f, 0.f, 1.0f },
		/* SuperV8     */ { "super_v8",    750.f, 7200.f, 4.f, 8,  6, 0.74f, 0.32f, 0.5f,  0.38f, 190.f, 850.f,  2.3f, 600.f,  2700.f, 0.15f, 2.1f, 0.15f, 0.7f, 1.0f, 0.7f, 0.3f,  0.9f, 0.f, 1.0f },
		/* RaceV8      */ { "race_v8",     1100.f, 9600.f, 4.f, 8,  7, 0.79f, 0.07f, 0.25f, 0.30f, 360.f, 2100.f, 3.0f, 1200.f, 5000.f, 0.35f, 2.0f, 0.35f, 0.0f, 0.4f, 0.0f, 0.0f,  0.7f, 0.f, 0.95f },
		/* V12Thunder  */ { "v12_thunder", 850.f, 8800.f, 6.f, 12, 7, 0.78f, 0.12f, 0.4f,  0.36f, 220.f, 1100.f, 2.4f, 800.f,  3900.f, 0.20f, 2.3f, 0.20f, 0.0f, 0.0f, 0.0f, 0.0f,  1.0f, 0.f, 1.0f },
		/* Electric    */ { "electric",    0.f,   16000.f,1.f, 1,  1, 1.0f,  0.0f,  0.0f,  0.5f,  0.f,   0.f,    1.0f, 1000.f, 3000.f, 0.0f,  1.0f, 0.0f,  0.0f, 0.6f, 0.0f, 0.0f,  0.0f, 1.f, 1.0f },
	};

	const FApexEngineProfile& Get(int32 Index)
	{
		return Table[(Index >= 0 && Index < Num) ? Index : 0];
	}
}

// =============================================================================================
// Engine synth core (audio thread / offline)
// =============================================================================================

namespace
{
	constexpr int32 GControlBlock = 32;
}

void FApexEngineSynthCore::Init(float InSampleRate, uint32 Seed)
{
	using namespace ApexDsp;
	SR = FMath::Max(InSampleRate, 8000.f);
	KRpm = SmoothCoef(0.055f, SR);
	KLoad = SmoothCoef(0.04f, SR);
	KSlow = SmoothCoef(0.25f, SR);
	KFast = SmoothCoef(0.05f, SR);
	KGain = SmoothCoef(0.05f, SR);
	KPitch = SmoothCoef(0.08f, SR);
	ShiftDecay = FMath::Exp(-1.f / (0.11f * SR));
	BovDecay = FMath::Exp(-1.f / (0.2f * SR));
	PopDecay = FMath::Exp(-1.f / (0.007f * SR));
	Rng.Seed(Seed);
	bPrimed = false;
	SetProfile(ProfileIndex);
}

void FApexEngineSynthCore::SetProfile(int32 Index)
{
	ProfileIndex = (Index >= 0 && Index < ApexEngineProfiles::Num) ? Index : 0;
	Prof = &ApexEngineProfiles::Get(ProfileIndex);
	// Fixed per-cylinder imbalance pattern (zero mean) so each engine has a stable "lope" signature.
	ApexDsp::FRng PatternRng;
	PatternRng.Seed(0x5EED1234u + (uint32)ProfileIndex * 7919u);
	const int32 N = FMath::Clamp(Prof->NumCyl, 1, 16);
	float Mean = 0.f;
	for (int32 c = 0; c < N; ++c)
	{
		CylPattern[c] = PatternRng.Bipolar();
		Mean += CylPattern[c];
	}
	Mean /= (float)N;
	for (int32 c = 0; c < N; ++c)
	{
		CylPattern[c] -= Mean;
	}
	Cyl = 0;
}

void FApexEngineSynthCore::Render(float* Out, int32 NumFrames, const FApexEngineTargets& Tg, uint32 ShiftCount, uint32 PopCount, uint32 BovCount)
{
	using namespace ApexDsp;
	if (!Prof)
	{
		SetProfile(ProfileIndex);
	}
	if (!bPrimed)
	{
		S = Tg;
		S.Gain = 0.f;
		SeenShift = ShiftCount;
		SeenPop = PopCount;
		SeenBov = BovCount;
		bPrimed = true;
	}

	// Fully silent (culled AI car, or muted): skip all DSP.
	if (Tg.Gain < 1e-4f && S.Gain < 1e-4f)
	{
		S = Tg;
		S.Gain = 0.f;
		SeenShift = ShiftCount;
		SeenPop = PopCount;
		SeenBov = BovCount;
		FMemory::Memzero(Out, sizeof(float) * NumFrames);
		return;
	}

	const FApexEngineProfile& P = *Prof;
	const bool bElectric = P.Electric > 0.5f;

	if (ShiftCount != SeenShift)
	{
		SeenShift = ShiftCount;
		if (!bElectric)
		{
			ShiftEnv = 1.f;
			ClunkEnv = 1.f;
		}
	}
	if (PopCount != SeenPop)
	{
		SeenPop = PopCount;
		if (P.Pops > 0.05f)
		{
			PopsRemaining = 2 + (int32)(Rng.NextU32() % (uint32)(2 + (int32)(4.f * P.Pops)));
			PopTimer = (0.015f + 0.05f * Rng.Unit()) * SR;
		}
	}
	if (BovCount != SeenBov)
	{
		SeenBov = BovCount;
		if (P.Bov > 0.01f)
		{
			BovEnv = 1.f;
			BovSweep = 1.f;
		}
	}

	const float InvSR = 1.f / SR;
	const float ClunkDecay = FMath::Exp(-1.f / (0.03f * SR));
	const float RoadA = OnePoleCoef(160.f, SR);
	const float RoadA2 = OnePoleCoef(900.f, SR);
	const float WindA = OnePoleCoef(320.f, SR);
	const float NitA = OnePoleCoef(260.f, SR);
	const float PopA = OnePoleCoef(1700.f, SR);
	const int32 NumCyl = FMath::Clamp(P.NumCyl, 1, 16);

	int32 Index = 0;
	while (Index < NumFrames)
	{
		const int32 BlockEnd = FMath::Min(Index + GControlBlock, NumFrames);

		// --- control rate ---
		const float Rpm = P.IdleRpm + (P.RedlineRpm - P.IdleRpm) * S.Rpm01;
		const float LoadEff = FMath::Clamp(S.Load * 0.85f + S.Nitro * 0.4f, 0.f, 1.f) * (1.f - 0.85f * ShiftEnv);
		const float Ff = FMath::Max(Rpm / 60.f * P.FiringOrder, 8.f) * S.Pitch;
		const float IncF = Ff * InvSR;
		const float PW = P.PulseWidth * (1.f - 0.25f * LoadEff);
		const float LpA = OnePoleCoef(FMath::Min(P.Bright + P.BrightLoad * LoadEff + 1800.f * S.Rpm01, 14000.f) * S.Pitch, SR);
		const float Drive = 0.5f + 0.35f * P.Drive * (0.5f + LoadEff);
		// Revs make it louder and more direct: past the exhaust formants the raw pulse takes over (the redline scream).
		const float EngLevel = (0.38f + 0.62f * LoadEff) * P.Level * (1.f - 0.45f * ShiftEnv) * (0.72f + 0.5f * S.Rpm01) * (1.f - 0.1f * S.Nitro);
		const float DirectLevel = 0.35f + 0.5f * S.Rpm01 * S.Rpm01;
		const float IncTurbo = (1200.f + 3800.f * S.Spool) * S.Pitch * InvSR;
		const float WhineLevel = P.TurboWhine * S.Spool * S.Spool * 0.035f + S.Nitro * 0.015f;
		const float HissLevel = P.TurboWhine * S.Spool * 0.02f + S.Nitro * 0.05f;
		const float IncSuper = Rpm / 60.f * 26.f * S.Pitch * InvSR;
		const float SuperLevel = P.SuperWhine * (0.25f + 0.75f * LoadEff) * S.Rpm01 * 0.045f;
		if (!bElectric)
		{
			Form1.Set(P.Formant1 * (0.85f + 0.35f * S.Rpm01) * S.Pitch, P.FormantQ, SR);
			Form2.Set(P.Formant2 * (0.9f + 0.25f * S.Rpm01) * S.Pitch, P.FormantQ * 1.3f, SR);
		}

		// Tyre squeal: two resonant bands wandering around ~1.05 kHz plus a faint chirp tone.
		SquealJitter += 0.06f * (Rng.Bipolar() - SquealJitter);
		const float SqLfo = Sine(PhSqLfo, 2.3f * GControlBlock * InvSR);
		const float SqCenter = (1050.f + 80.f * SqLfo + 300.f * SquealJitter) * S.Pitch;
		if (S.Skid > 0.001f)
		{
			SqSvf1.Set(SqCenter, 8.f, SR);
			SqSvf2.Set(SqCenter * 1.62f, 10.f, SR);
		}
		const float IncSqTone = SqCenter * 1.01f * InvSR;

		// Wind: a broadband low rumble plus a band that climbs with speed, gusting slowly.
		const float GustLfo = Sine(PhGust, 0.23f * GControlBlock * InvSR);
		GustLevel += 0.01f * ((0.5f + 0.5f * GustLfo) * (0.7f + 0.3f * Rng.Unit()) - GustLevel);
		if (S.Wind > 0.001f)
		{
			WindSvf.Set(700.f + 2200.f * FMath::Min(S.Wind, 1.2f), 0.7f, SR);
		}

		// Scrape: a resonant band wandering 2.3-3.8 kHz.
		ScrapeJitter += 0.08f * (Rng.Bipolar() - ScrapeJitter);
		if (S.Scrape > 0.001f)
		{
			ScrSvf.Set(3000.f + 800.f * ScrapeJitter, 3.f, SR);
		}

		// Blow-off: a hiss band sweeping down as the valve closes.
		if (BovEnv > 0.001f)
		{
			BovSweep *= 0.985f;
			BovSvf.Set(900.f + 2600.f * BovSweep, 1.6f, SR);
		}
		if (S.Nitro > 0.001f)
		{
			NitSvf.Set(700.f + 1300.f * S.Nitro, 0.8f, SR);
		}

		// Perfect nitro: the afterburner note climbs a fifth as the tier takes hold.
		const float IncRing = 740.f * (1.f + 0.5f * S.Perfect) * S.Pitch * InvSR;
		if (S.Shock > 0.02f && Rng.Unit() < 0.05f * S.Shock)
		{
			ShockCrackle = 0.5f + 0.5f * Rng.Unit();
		}

		// Electric motor voice (control-rate frequencies).
		const float Fe = (55.f + 1500.f * S.Rpm01) * S.Pitch;
		const float IncE = Fe * InvSR;
		const float IncInv = (2400.f + 4200.f * S.Rpm01) * S.Pitch * InvSR;
		const float ElecA = OnePoleCoef(300.f + 1500.f * LoadEff, SR);

		for (; Index < BlockEnd; ++Index)
		{
			// --- parameter smoothing ---
			S.Rpm01 += KRpm * (Tg.Rpm01 - S.Rpm01);
			S.Load += KLoad * (Tg.Load - S.Load);
			S.Nitro += KSlow * (Tg.Nitro - S.Nitro);
			S.Perfect += KSlow * (Tg.Perfect - S.Perfect);
			S.Shock += KFast * (Tg.Shock - S.Shock);
			S.Spool += KFast * (Tg.Spool - S.Spool);
			S.Skid += KFast * (Tg.Skid - S.Skid);
			S.Wind += KSlow * (Tg.Wind - S.Wind);
			S.Road += KSlow * (Tg.Road - S.Road);
			S.Scrape += KFast * (Tg.Scrape - S.Scrape);
			S.Gain += KGain * (Tg.Gain - S.Gain);
			S.Pitch += KPitch * (Tg.Pitch - S.Pitch);
			S.JetMix += KSlow * (Tg.JetMix - S.JetMix);
			ShiftEnv *= ShiftDecay;
			BovEnv *= BovDecay;
			PopEnv *= PopDecay;
			ClunkEnv *= ClunkDecay;

			const float Noise = Rng.Bipolar();
			NoiseLp += 0.5f * (Noise - NoiseLp);
			const float HighNoise = Noise - NoiseLp;

			// --- engine core ---
			float EngOut = 0.f;
			if (!bElectric)
			{
				const float PhPrev = PhF;
				const float Pl = Pulse(PhF, IncF, PW);
				if (PhF < PhPrev)
				{
					// Next cylinder fires: imbalance + jitter; during the upshift ignition cut, random misfires ("brap").
					Cyl = (Cyl + 1) % NumCyl;
					CylAmp = 1.f + P.Unevenness * (CylPattern[Cyl] + 0.3f * Rng.Bipolar());
					if (ShiftEnv > 0.35f && P.Pops > 0.5f && Rng.Unit() < 0.5f)
					{
						CylAmp *= 0.15f;
					}
				}
				Dc += 0.002f * (Pl - Dc);
				const float X = (Pl - Dc) * CylAmp;
				const float Ex = X * DirectLevel + Form1.BandPass(X) * Form1.K * 0.9f + Form2.BandPass(X) * Form2.K * 0.5f;   // unity-peak formants
				const float Sub = Sine(PhSub, IncF * 0.5f) * P.HalfOrder * 0.6f * CylAmp;
				const float Mech = (Saw(PhM1, IncF * 2.003f) * 0.5f + Sine(PhM2, IncF * 3.f)) * P.Mech * (0.3f + 0.7f * S.Rpm01) * 0.35f;
				const float Rasp = HighNoise * (Pl > 0.f ? 1.f : 0.25f) * P.Rasp * (0.3f + LoadEff) * 0.5f;
				const float Eng = SoftClip((Ex + Sub + Mech + Rasp) * Drive);
				EngLp1 += LpA * (Eng - EngLp1);
				EngLp2 += LpA * (EngLp1 - EngLp2);
				EngOut = EngLp2 * EngLevel;
				EngOut += Sine(PhClunk, 95.f * InvSR) * ClunkEnv * 0.12f;   // gear engagement thunk
			}
			else
			{
				const float E = Sine(PhE[0], IncE) * 0.45f + Sine(PhE[1], IncE * 2.f) * (0.15f + 0.25f * LoadEff)
					+ Sine(PhE[2], IncE * 3.01f) * 0.12f + Sine(PhE[3], IncE * 0.5f) * 0.35f;
				const float Inv = Sine(PhE[4], IncInv) * 0.035f * (0.3f + 0.7f * LoadEff);
				ElecLp += ElecA * (Saw(PhE[5], IncE * 0.25f) - ElecLp);
				EngOut = SoftClip((E + Inv + ElecLp * 0.3f) * 1.2f) * EngLevel;
			}

			// --- forced induction ---
			HissLp += 0.3f * (Noise - HissLp);
			const float Hiss = (Noise - HissLp) * HissLevel;
			const float Whine = Sine(PhTurbo, IncTurbo) * WhineLevel;
			const float Super = (Sine(PhSuper, IncSuper) + 0.4f * Sine(PhSuper2, IncSuper * 2.f)) * SuperLevel;
			float Bov = 0.f;
			if (BovEnv > 0.001f)
			{
				const float Flutter = P.BovFlutter > 0.01f ? 1.f - P.BovFlutter * 0.8f * (0.5f + 0.5f * Sine(PhFlutter, 21.f * InvSR)) : 1.f;
				Bov = BovSvf.BandPass(Noise) * BovEnv * P.Bov * 0.55f * Flutter;
			}

			// --- overrun pops ---
			if (PopsRemaining > 0)
			{
				PopTimer -= 1.f;
				if (PopTimer <= 0.f)
				{
					PopEnv = 0.6f + 0.4f * Rng.Unit();
					--PopsRemaining;
					PopTimer = (0.035f + 0.08f * Rng.Unit()) * SR;
				}
			}
			PopLp += PopA * (Noise - PopLp);
			const float Pop = PopLp * PopEnv * 2.4f * P.Pops;

			// --- nitro jet rush ---
			float Nit = 0.f;
			if (S.Nitro > 0.001f)
			{
				NitLp += NitA * (Noise - NitLp);
				Nit = (NitSvf.BandPass(Noise) * 0.7f + NitLp * 1.7f) * S.Nitro;   // loud enough to sit on top of a V12 at full load
				if (S.Perfect > 0.001f)
				{
					const float Ring = Sine(PhRing, IncRing) + 0.45f * Sine(PhRing2, IncRing * 2.006f);
					Nit += (Ring * 0.16f + HighNoise * 0.18f) * S.Perfect;
				}
				if (S.Shock > 0.001f)
				{
					const float Throb = 0.65f + 0.35f * Sine(PhThrob, 11.f * InvSR);
					ShockCrackle *= PopDecay;
					ShockLp += PopA * (Noise * ShockCrackle - ShockLp);
					Nit += (SoftClip(1.8f * Sine(PhGrowl, 47.f * InvSR)) * 0.34f * Throb + ShockLp * 1.8f) * S.Shock;
				}
			}

			// --- tyres ---
			float Squeal = 0.f;
			if (S.Skid > 0.001f)
			{
				Squeal = (SqSvf1.BandPass(Noise) * 0.9f + SqSvf2.BandPass(Noise) * 0.45f + Sine(PhSqTone, IncSqTone) * 0.05f * (0.5f + 0.5f * SqLfo)) * S.Skid * 0.9f;
			}
			RoadLp += RoadA * (Noise - RoadLp);
			RoadLp2 += RoadA2 * (Noise - RoadLp2);
			const float Road = (RoadLp * 1.6f + RoadLp2 * 0.12f) * S.Road * 0.35f;

			// --- wind (player only; the game thread sends 0 for AI) ---
			float Wind = 0.f;
			if (S.Wind > 0.001f)
			{
				WindLp += WindA * (Noise - WindLp);
				Wind = (WindLp * 0.9f + WindSvf.BandPass(Noise) * 0.5f * FMath::Min(S.Wind, 1.3f)) * S.Wind * 0.42f * (0.75f + 0.25f * GustLevel);
			}

			// --- metal scrape ---
			float Scrape = 0.f;
			if (S.Scrape > 0.001f)
			{
				if (Rng.Unit() < 0.004f)
				{
					GrindEnv = 0.5f + 0.5f * Rng.Unit();
				}
				GrindEnv *= 0.9985f;
				const float Metal = Sine(PhScr[0], 1270.f * (1.f + 0.02f * ScrapeJitter) * InvSR) + 0.7f * Sine(PhScr[1], 2290.f * InvSR) + 0.5f * Sine(PhScr[2], 3410.f * (1.f - 0.02f * ScrapeJitter) * InvSR);
				Scrape = (ScrSvf.BandPass(Noise) * 1.1f * (0.4f + 0.6f * GrindEnv) + Metal * 0.06f * (0.3f + 0.7f * GrindEnv)) * S.Scrape * 0.7f;
			}

			Nit *= S.JetMix;
			const float Mix = EngOut + Whine + Hiss + Super + Bov + Pop + Nit + Squeal + Road + Wind + Scrape;
			OutDc += 0.0008f * (Mix - OutDc);   // ~6 Hz DC blocker (saturation of asymmetric pulses makes DC)
			Out[Index] = SoftClip((Mix - OutDc) * S.Gain * 0.9f);
		}
	}
}
// @portable-end

// =============================================================================================
// Component (game thread)
// =============================================================================================

namespace
{
	constexpr float GSpeedOfSoundCms = 34300.f;
	constexpr float GTopGearSpan = 1.08f;     // top gear reaches redline at 108% of the car's top speed (nitro)

	/** AI engine voices alive (game thread only), for the closest-N cap and the stats line. */
	TArray<UApexEngineAudioComponent*>& AIEngineRegistry()
	{
		static TArray<UApexEngineAudioComponent*> Registry;
		return Registry;
	}

	float NitroTierIntensity(EApexNitroTier Tier)
	{
		switch (Tier)
		{
		case EApexNitroTier::Normal:    return 0.75f;
		case EApexNitroTier::Perfect:   return 0.9f;
		case EApexNitroTier::Shockwave: return 1.0f;
		default:                        return 0.f;
		}
	}
}

int32 UApexEngineAudioComponent::PickProfile(FName CarId, EApexCarClass Class, EApexBodyStyle BodyStyle)
{
	using namespace ApexEngineProfiles;
	static const TPair<FName, int32> ById[] = {
		{ FName(TEXT("sparrow")), Rally4 },     { FName(TEXT("bulldog")), MuscleV8 },   { FName(TEXT("kestrel")), Flat6 },
		{ FName(TEXT("hexrunner")), TurboDrift4 }, { FName(TEXT("vanta")), V10 },       { FName(TEXT("aurora")), V12GT },
		{ FName(TEXT("ironclad")), SuperV8 },   { FName(TEXT("novazero")), RaceV8 },    { FName(TEXT("spectre")), V12Thunder },
		{ FName(TEXT("phantomx")), Electric },
	};
	for (const TPair<FName, int32>& Entry : ById)
	{
		if (Entry.Key == CarId)
		{
			return Entry.Value;
		}
	}
	if (BodyStyle == EApexBodyStyle::Muscle)
	{
		return Class >= EApexCarClass::A ? SuperV8 : MuscleV8;
	}
	switch (Class)
	{
	case EApexCarClass::D: return Rally4;
	case EApexCarClass::C: return BodyStyle == EApexBodyStyle::Hatch ? TurboDrift4 : Flat6;
	case EApexCarClass::B: return BodyStyle == EApexBodyStyle::Hatch ? TurboDrift4 : Flat6;
	case EApexCarClass::A: return V10;
	case EApexCarClass::S: return BodyStyle == EApexBodyStyle::Prototype ? RaceV8 : V12Thunder;
	default:               return Flat6;
	}
}

FString UApexEngineAudioComponent::DescribeVoices(const UWorld* World)
{
	int32 Total = 0;
	int32 Audible = 0;
	for (const UApexEngineAudioComponent* C : AIEngineRegistry())
	{
		if (C && C->GetWorld() == World)
		{
			++Total;
			Audible += C->bAudible ? 1 : 0;
		}
	}
	FString Player = TEXT("none");
	if (const AApexVehicle* PV = World ? Cast<AApexVehicle>(UGameplayStatics::GetPlayerPawn(World, 0)) : nullptr)
	{
		if (const UApexEngineAudioComponent* E = PV->GetEngineAudio())
		{
			Player = FString::Printf(TEXT("%s gear %d/%d rpm %.2f spool %.2f scrape %.2f shifts %u pops %u bov %u"),
				UTF8_TO_TCHAR(ApexEngineProfiles::Get(E->Profile).Name), E->Gear + 1, ApexEngineProfiles::Get(E->Profile).NumGears,
				E->LastRpm01, E->Spool, E->ScrapeLevel, E->ShiftCount, E->PopCount, E->BovCount);
		}
	}
	return FString::Printf(TEXT("AI engines %d audible / %d alive; player %s"), Audible, Total, *Player);
}

UApexEngineAudioComponent::UApexEngineAudioComponent(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer)
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.bStartWithTickEnabled = true;
	PrimaryComponentTick.TickGroup = TG_PostPhysics;
	// Started explicitly once we know whether this is the player car (SetupFromSpec runs after BeginPlay).
	bAutoActivate = false;
	bAllowSpatialization = true;
}

void UApexEngineAudioComponent::BeginPlay()
{
	Super::BeginPlay();
	Vehicle = Cast<AApexVehicle>(GetOwner());

	// Defensive: if the vehicle forgot to attach us, follow the car so spatialization works.
	if (AActor* Owner = GetOwner())
	{
		USceneComponent* Root = Owner->GetRootComponent();
		if (Root && Root != this && !GetAttachParent())
		{
			AttachToComponent(Root, FAttachmentTransformRules::KeepRelativeTransform);
		}
	}
}

void UApexEngineAudioComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	AIEngineRegistry().Remove(this);
	if (bHitBound && Vehicle && Vehicle->GetBody())
	{
		Vehicle->GetBody()->OnComponentHit.RemoveDynamic(this, &UApexEngineAudioComponent::OnBodyHit);
	}
	bHitBound = false;
	if (bConfigured && ApexAudio::IsVerbose())
	{
		UE_LOG(LogApexAudio, Display, TEXT("ApexAudio: engine stop %s (%s)"), *ProfileCarId.ToString(), bConfiguredAsPlayer ? TEXT("player") : TEXT("AI"));
	}
	Stop();
	bConfigured = false;
	Super::EndPlay(EndPlayReason);
}

void UApexEngineAudioComponent::ConfigureAndStart(bool bPlayer)
{
	if (bConfigured)
	{
		Stop();
	}

	// These must be set before Start(): USynthComponent copies them onto its internal UAudioComponent there.
	// UE-API-CHECK: confirm USynthComponent::Start() (re)applies bAllowSpatialization / AttenuationOverrides on restart.
	bAllowSpatialization = !bPlayer;
	bOverrideAttenuation = !bPlayer;
	if (!bPlayer)
	{
		FSoundAttenuationSettings& Att = AttenuationOverrides; // UE-API-CHECK: FSoundAttenuationSettings field names in 5.8
		Att.bAttenuate = true;
		Att.bSpatialize = true;
		Att.AttenuationShape = EAttenuationShape::Sphere;
		Att.AttenuationShapeExtents = FVector(AIInnerRadius, 0.f, 0.f);
		Att.FalloffDistance = AIFalloffDistance;
		Att.DistanceAlgorithm = EAttenuationDistanceModel::NaturalSound;
		Att.dBAttenuationAtMax = -55.f;
		Att.bAttenuateWithLPF = true;   // distant cars sound muffled
		Att.LPFRadiusMin = AIInnerRadius * 2.f;
		Att.LPFRadiusMax = AIInnerRadius + AIFalloffDistance;
		AIEngineRegistry().AddUnique(this);
	}
	else
	{
		AIEngineRegistry().Remove(this);
	}

	if (!bHitBound && Vehicle && Vehicle->GetBody())
	{
		Vehicle->GetBody()->OnComponentHit.AddUniqueDynamic(this, &UApexEngineAudioComponent::OnBodyHit);
		bHitBound = true;
	}

	bConfigured = true;
	bConfiguredAsPlayer = bPlayer;
	bCaptureAsPlayer.store(bPlayer, std::memory_order_relaxed);
	UpdateProfile();
	Start();
	if (ApexAudio::IsVerbose())
	{
		UE_LOG(LogApexAudio, Display, TEXT("ApexAudio: engine start %s profile %s (%s, %d gears)"), *ProfileCarId.ToString(),
			UTF8_TO_TCHAR(ApexEngineProfiles::Get(Profile).Name), bPlayer ? TEXT("player 2D") : TEXT("AI 3D"), ApexEngineProfiles::Get(Profile).NumGears);
	}
}

void UApexEngineAudioComponent::UpdateProfile()
{
	if (!Vehicle)
	{
		return;
	}
	const FApexCarSpec& Spec = Vehicle->GetSpec();
	if (Spec.Id == ProfileCarId && bConfigured)
	{
		return;
	}
	const bool bChanged = !ProfileCarId.IsNone() && Spec.Id != ProfileCarId;
	ProfileCarId = Spec.Id;
	Profile = PickProfile(Spec.Id, Spec.Class, Spec.BodyStyle);
	AtProfile.store(Profile, std::memory_order_relaxed);
	Gear = 0;
	// Showroom: a fresh car on the turntable gets a rev blip.
	if (Vehicle->IsPreviewMode() && (bChanged || PreviewRevTimer < 0.f))
	{
		PreviewRevTimer = 0.f;
	}
	if (bChanged && ApexAudio::IsVerbose())
	{
		UE_LOG(LogApexAudio, Display, TEXT("ApexAudio: engine profile %s -> %s"), *ProfileCarId.ToString(), UTF8_TO_TCHAR(ApexEngineProfiles::Get(Profile).Name));
	}
}

void UApexEngineAudioComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);

	if (!Vehicle)
	{
		Vehicle = Cast<AApexVehicle>(GetOwner());
		if (!Vehicle)
		{
			return;
		}
	}

	const bool bPlayer = Vehicle->IsPlayerCar();
	if (!bConfigured || bPlayer != bConfiguredAsPlayer)
	{
		ConfigureAndStart(bPlayer);
	}
	UpdateProfile();
	PushParams(FMath::Clamp(DeltaTime, 0.0001f, 0.1f));
}

void UApexEngineAudioComponent::OnBodyHit(UPrimitiveComponent* HitComp, AActor* OtherActor, UPrimitiveComponent* OtherComp, FVector NormalImpulse, const FHitResult& Hit)
{
	if (!Vehicle || Vehicle->IsWrecked() || Vehicle->IsPreviewMode())
	{
		return;
	}
	const FVector N = FVector(Hit.ImpactNormal);
	if (FVector::DotProduct(N, Vehicle->GetActorUpVector()) > 0.7f)
	{
		return; // the road
	}
	const float Mass = FMath::Max(Vehicle->GetSpec().MassKg, 100.f);
	const float Dv = (float)NormalImpulse.Size() / Mass;
	const FVector Vel = Vehicle->GetVelocity();
	const FVector Tangential = Vel - N * FVector::DotProduct(Vel, N);
	const float ScrapeKmh = (float)Tangential.Size() * 0.036f;

	if (ScrapeKmh > 25.f)
	{
		ScrapeLevel = FMath::Max(ScrapeLevel, FMath::Clamp(ScrapeKmh / 180.f, 0.25f, 1.f));
		ScrapeHoldTimer = 0.15f;
	}

	// Medium knocks get a Bump; big ones are the FX component's Crash.
	const double Now = FPlatformTime::Seconds();
	if (Dv > 110.f && Dv <= 350.f && Now - LastBumpTime > 0.25 && (bConfiguredAsPlayer || bAudible))
	{
		LastBumpTime = Now;
		FVector Loc = bConfiguredAsPlayer ? FVector::ZeroVector : FVector(Hit.ImpactPoint);
		if (!bConfiguredAsPlayer && Loc.IsNearlyZero())
		{
			Loc.Z += 1.f;
		}
		ApexSfx::Play(this, EApexSfx::Bump, Loc, FMath::Clamp(Dv / 350.f, 0.35f, 1.f));
	}
}

int32 UApexEngineAudioComponent::GetAIRank() const
{
	// Hysteresis: an audible car only counts rivals that are clearly (15%) closer, so two cars at similar range
	// don't flap in and out of the cap.
	const float MyDistance = bAudible ? LastListenerDistance * 0.85f : LastListenerDistance;
	int32 Rank = 0;
	const UWorld* World = GetWorld();
	for (const UApexEngineAudioComponent* Other : AIEngineRegistry())
	{
		if (Other && Other != this && Other->GetWorld() == World && Other->LastListenerDistance >= 0.f && Other->LastListenerDistance < MyDistance)
		{
			++Rank;
		}
	}
	return Rank;
}

float UApexEngineAudioComponent::ComputeGearRpm(float S, float Throttle, bool bGrounded, bool bWrecked, float DeltaTime)
{
	const FApexEngineProfile& P = ApexEngineProfiles::Get(Profile);
	const int32 N = FMath::Max(P.NumGears, 1);
	auto GearTop = [&P, N](int32 G) { return GTopGearSpan * FMath::Pow(P.GearStep, (float)(N - 1 - G)); };

	if (N == 1)
	{
		// Electric: single speed, the motor note just climbs.
		Gear = 0;
		return FMath::Clamp(0.03f + S / GTopGearSpan, 0.03f, 1.02f) * (0.96f + 0.04f * Throttle);
	}

	Gear = FMath::Clamp(Gear, 0, N - 1);
	while (Gear < N - 1 && S > GearTop(Gear) * 0.97f)
	{
		++Gear;
		if (Throttle > 0.3f && bGrounded && !bWrecked)
		{
			++ShiftCount; // audible upshift: ignition cut + clunk (+ blow-off on turbo cars)
			ShiftCutTimer = 0.12f;
			if (P.Bov > 0.f && Spool > 0.5f)
			{
				++BovCount;
				Spool *= 0.5f;
			}
		}
	}
	// (0.62 let the revs sag to half before changing down, so the engine lugged through every corner in fifth.)
	while (Gear > 0 && S < GearTop(Gear - 1) * 0.78f)
	{
		--Gear;
		if (Throttle < 0.3f && bGrounded && !bWrecked && S > 0.08f)
		{
			BlipTimer = 0.2f;  // rev-matched downshift
			if (P.Pops > 0.5f)
			{
				++PopCount;
			}
		}
	}

	constexpr float Idle = 0.08f;
	float Rpm = S / GearTop(Gear);
	if (S < 0.03f)
	{
		Rpm = Idle + 0.8f * Throttle;   // revving at a standstill (countdown!)
	}
	else if (Gear == 0)
	{
		// Launch: the clutch bites and holds the revs until first gear catches up with the road speed.
		Rpm = FMath::Max(Rpm, Idle + 0.6f * Throttle);
	}
	Rpm = FMath::Max(Rpm, Idle);
	Rpm *= 0.94f + 0.06f * Throttle;   // off-throttle the note sags

	if (BlipTimer > 0.f)
	{
		BlipTimer -= DeltaTime;
		const float U = 1.f - FMath::Max(BlipTimer, 0.f) / 0.2f;
		Rpm = FMath::Min(Rpm + 0.2f * FMath::Sin(PI * U), 1.f);
	}

	// Rev limiter: bounce off the cut when pinned at the top.
	if (Rpm >= 0.995f && Throttle > 0.6f)
	{
		LimiterTimer += DeltaTime;
		if (FMath::Fmod(LimiterTimer, 0.09f) < 0.045f)
		{
			Rpm = 0.93f;
		}
	}
	else
	{
		LimiterTimer = 0.f;
	}
	return Rpm;
}

void UApexEngineAudioComponent::PushParams(float DeltaTime)
{
	AApexVehicle* V = Vehicle;
	const bool bPlayer = bConfiguredAsPlayer;
	const FApexEngineProfile& P = ApexEngineProfiles::Get(Profile);
	const bool bPreview = V->IsPreviewMode();

	const float TopKmh = FMath::Max(V->GetTopSpeedKmh(), 50.f);
	const float SpeedKmh = FMath::Abs(V->GetForwardSpeedKmh());
	const float S = FMath::Clamp(SpeedKmh / TopKmh, 0.f, 1.3f);
	float Throttle = FMath::Clamp(FMath::Abs(V->GetThrottle()), 0.f, 1.f);
	const bool bAirborne = V->IsAirborne();
	const bool bWrecked = V->IsWrecked();
	const EApexNitroTier Tier = V->GetNitroTier();
	const bool bGrounded = !bAirborne && V->GetNumWheelsOnGround() > 0;

	// Showroom rev: two blips when a car rolls onto the turntable.
	if (bPreview && PreviewRevTimer >= 0.f)
	{
		PreviewRevTimer += DeltaTime;
		const float T = PreviewRevTimer;
		Throttle = (T > 0.15f && T < 0.55f) || (T > 1.15f && T < 1.4f) ? 1.f : 0.f;
		if (T > 2.2f)
		{
			PreviewRevTimer = -2.f;   // done (stays negative until the next car)
		}
	}

	// --- gearbox ---
	float RpmTarget = ComputeGearRpm(S, Throttle, bGrounded, bWrecked, DeltaTime);
	ShiftCutTimer = FMath::Max(0.f, ShiftCutTimer - DeltaTime);

	// Free-revving in the air: the engine screams.
	AirRevBlend = FMath::FInterpTo(AirRevBlend, bAirborne ? 1.f : 0.f, DeltaTime, bAirborne ? 4.f : 10.f);
	RpmTarget = FMath::Lerp(RpmTarget, 0.5f + 0.48f * Throttle, AirRevBlend);

	// Respect the vehicle's own RPM signal a little (it may encode wheelspin, boost pads, etc.).
	if (!bPreview)
	{
		RpmTarget = FMath::Lerp(RpmTarget, FMath::Clamp(V->GetEngineRPM01(), 0.f, 1.f), FMath::Clamp(VehicleRpmBlend, 0.f, 1.f));
	}
	if (bWrecked)
	{
		RpmTarget = 0.1f;
	}
	LastRpm01 = RpmTarget;

	// Overrun crackle on a sharp lift at high revs.
	if (PrevThrottle > 0.6f && Throttle < 0.15f && RpmTarget > 0.45f && !bWrecked)
	{
		++PopCount;
		if (P.Bov > 0.f && Spool > 0.45f)
		{
			++BovCount;
			Spool *= 0.3f;
		}
	}
	PrevThrottle = Throttle;

	// --- turbo spool ---
	const float NitroTarget = bWrecked ? 0.f : NitroTierIntensity(Tier);
	if (PrevNitro > 0.f && NitroTarget <= 0.f && !bWrecked)
	{
		++PopCount;   // the unburnt charge pops in the exhaust when the boost cuts
	}
	PrevNitro = NitroTarget;
	const float SpoolTarget = P.TurboWhine > 0.f && !bWrecked ? FMath::Clamp(Throttle * FMath::Clamp(RpmTarget * 1.4f - 0.25f, 0.f, 1.f) + NitroTarget * 0.25f, 0.f, 1.f) : 0.f;
	Spool = FMath::FInterpTo(Spool, SpoolTarget, DeltaTime, SpoolTarget > Spool ? 2.2f : 5.f);
	const float Load = FMath::Clamp(Throttle * (ShiftCutTimer > 0.f ? 0.2f : 1.f) + 0.3f * NitroTarget, 0.f, 1.f);

	// --- tyres / wind / road / scrape ---
	float SkidTarget = 0.f;
	if (bGrounded && !bWrecked && SpeedKmh > 20.f)
	{
		int32 NumSkidding = 0;
		for (int32 i = 0; i < 4; ++i)
		{
			NumSkidding += V->IsWheelSkidding(i) ? 1 : 0;
		}
		SkidTarget = NumSkidding / 4.f;
		if (V->IsDrifting())
		{
			SkidTarget = FMath::Max(SkidTarget, 0.55f + 0.45f * FMath::Clamp(FMath::Abs(V->GetDriftAngle()) / 35.f, 0.f, 1.f));
		}
		SkidTarget *= FMath::Clamp((SpeedKmh - 20.f) / 60.f, 0.f, 1.f);
	}
	const float WindTarget = bPlayer ? FMath::Clamp(S * S, 0.f, 1.3f) * (bAirborne ? 1.25f : 1.f) : 0.f;
	const float RoadTarget = bPlayer && bGrounded && !bWrecked ? FMath::Clamp(S * 1.3f, 0.f, 1.f) : 0.f;
	if (ScrapeHoldTimer > 0.f)
	{
		ScrapeHoldTimer -= DeltaTime;
	}
	else
	{
		ScrapeLevel = FMath::Max(0.f, ScrapeLevel - DeltaTime * 6.f);
	}

	// --- level ---
	float Master = 1.f;
	if (const UApexGameInstance* GI = UApexGameInstance::Get(this))
	{
		Master = GI->GetMasterVolume();
	}
	float GainTarget = (bPlayer ? PlayerVolume : AIVolume) * Master;
	if (bWrecked)
	{
		GainTarget *= 0.25f;
	}
	if (bPreview)
	{
		GainTarget *= PreviewVolumeScale;
	}

	// --- AI: distance cull, closest-N cap, Doppler ---
	float PitchTarget = 1.f;
	float CaptureGain = 1.f;
	if (!bPlayer)
	{
		APlayerCameraManager* PCM = CachedCameraManager.Get();
		if (!PCM)
		{
			PCM = UGameplayStatics::GetPlayerCameraManager(this, 0);
			CachedCameraManager = PCM;
		}
		bool bNowAudible = true;
		if (PCM)
		{
			const float Dist = FVector::Dist(PCM->GetCameraLocation(), GetComponentLocation());
			if (LastListenerDistance >= 0.f)
			{
				const float Closing = (LastListenerDistance - Dist) / DeltaTime; // + approaching
				SmoothedClosingSpeed = FMath::FInterpTo(SmoothedClosingSpeed, FMath::Clamp(Closing, -6000.f, 6000.f), DeltaTime, 8.f);
			}
			LastListenerDistance = Dist;
			const float Vc = SmoothedClosingSpeed * DopplerScale;
			PitchTarget = FMath::Clamp(GSpeedOfSoundCms / FMath::Max(GSpeedOfSoundCms - Vc, 1000.f), 0.75f, 1.35f);
			bNowAudible = Dist <= AIInnerRadius + AIFalloffDistance * 1.05f && GetAIRank() < MaxAudibleAIEngines;
			const float A = FMath::Clamp((Dist - AIInnerRadius) / AIFalloffDistance, 0.f, 1.f);
			CaptureGain = FMath::Pow(10.f, -55.f * A / 20.f);
		}
		if (bNowAudible != bAudible && ApexAudio::IsVerbose())
		{
			UE_LOG(LogApexAudio, Display, TEXT("ApexAudio: AI engine %s %s (dist %.0f)"), *ProfileCarId.ToString(), bNowAudible ? TEXT("audible") : TEXT("culled"), LastListenerDistance);
		}
		bAudible = bNowAudible;
		if (!bAudible)
		{
			GainTarget = 0.f; // silent: the audio thread skips all DSP
		}
	}

	// Slow-mo (wreck) drags the whole engine down in pitch.
	const float Dilation = UGameplayStatics::GetGlobalTimeDilation(this);
	PitchTarget *= FMath::Lerp(0.55f, 1.f, FMath::Clamp(Dilation, 0.f, 1.f));

	AtRpm.store(FMath::Clamp(RpmTarget, 0.03f, 1.05f), std::memory_order_relaxed);
	AtLoad.store(bWrecked ? 0.f : Load, std::memory_order_relaxed);
	AtNitro.store(NitroTarget, std::memory_order_relaxed);
	AtJetMix.store(JetBlend, std::memory_order_relaxed);
	AtPerfect.store(!bWrecked && Tier == EApexNitroTier::Perfect ? 1.f : 0.f, std::memory_order_relaxed);
	AtShock.store(!bWrecked && Tier == EApexNitroTier::Shockwave ? 1.f : 0.f, std::memory_order_relaxed);
	AtSpool.store(Spool, std::memory_order_relaxed);
	AtSkid.store(FMath::Clamp(SkidTarget, 0.f, 1.f) * SquealBlend, std::memory_order_relaxed);
	AtWind.store(WindTarget, std::memory_order_relaxed);
	AtRoad.store(RoadTarget * RoadBlend, std::memory_order_relaxed);
	AtScrape.store(FMath::Clamp(ScrapeLevel, 0.f, 1.f) * ScrapeBlend, std::memory_order_relaxed);
	AtGain.store(FMath::Max(GainTarget, 0.f), std::memory_order_relaxed);
	AtPitch.store(PitchTarget, std::memory_order_relaxed);
	AtCaptureGain.store(CaptureGain, std::memory_order_relaxed);
	AtShiftCount.store(ShiftCount, std::memory_order_relaxed);
	AtPopCount.store(PopCount, std::memory_order_relaxed);
	AtBovCount.store(BovCount, std::memory_order_relaxed);
}

// ---------------------------------------------------------------------------------------------
// Audio thread
// ---------------------------------------------------------------------------------------------

bool UApexEngineAudioComponent::Init(int32& SampleRate)
{
	NumChannels = 1;
	SampleRateI = FMath::Max(SampleRate, 8000);
	Core.SetProfile(AtProfile.load(std::memory_order_relaxed));
	Core.Init((float)SampleRateI, 0xC0FFEEu ^ (uint32)(UPTRINT)this);
	return true;
}

int32 UApexEngineAudioComponent::OnGenerateAudio(float* OutAudio, int32 NumSamples)
{
	const int32 WantProfile = AtProfile.load(std::memory_order_relaxed);
	if (WantProfile != Core.GetProfile())
	{
		Core.SetProfile(WantProfile);
	}
	FApexEngineTargets Tg;
	Tg.Rpm01 = AtRpm.load(std::memory_order_relaxed);
	Tg.Load = AtLoad.load(std::memory_order_relaxed);
	Tg.Nitro = AtNitro.load(std::memory_order_relaxed);
	Tg.JetMix = AtJetMix.load(std::memory_order_relaxed);
	Tg.Perfect = AtPerfect.load(std::memory_order_relaxed);
	Tg.Shock = AtShock.load(std::memory_order_relaxed);
	Tg.Spool = AtSpool.load(std::memory_order_relaxed);
	Tg.Skid = AtSkid.load(std::memory_order_relaxed);
	Tg.Wind = AtWind.load(std::memory_order_relaxed);
	Tg.Road = AtRoad.load(std::memory_order_relaxed);
	Tg.Scrape = AtScrape.load(std::memory_order_relaxed);
	Tg.Gain = AtGain.load(std::memory_order_relaxed);
	Tg.Pitch = AtPitch.load(std::memory_order_relaxed);
	const bool bPlayer = bCaptureAsPlayer.load(std::memory_order_relaxed);
	const ApexAudio::EStem Stem = bPlayer ? ApexAudio::EStem::PlayerEngine : ApexAudio::EStem::AIEngines;
	const ApexAudio::FCostScope Cost(Stem, NumSamples, SampleRateI);
	Core.Render(OutAudio, NumSamples, Tg,
		AtShiftCount.load(std::memory_order_relaxed), AtPopCount.load(std::memory_order_relaxed), AtBovCount.load(std::memory_order_relaxed));

	ApexAudio::CaptureSubmit(this, Stem, OutAudio, NumSamples, 1, SampleRateI,
		bPlayer ? 1.f : AtCaptureGain.load(std::memory_order_relaxed));
	ApexAudio::ApplyMute(OutAudio, NumSamples);
	return NumSamples;
}
