// Standalone tests of the same air-control helper included by ApexVehicle.
#include "ApexAirControl.h"
#include "../../Game/Source/NeonApex/Public/ApexStuntLanding.h"
#include <cstdlib>
#include <iostream>
#include <string>

namespace
{
	int Checks = 0;
	void Check(bool Passed, const std::string& What)
	{
		++Checks;
		if (!Passed) { std::cerr << "FAIL: " << What << '\n'; std::exit(1); }
	}
	bool Close(double A, double B, double Epsilon = 1.e-5) { return std::abs(A - B) < Epsilon; }
	float Bank(float Angle) { return -std::remainder(Angle, 360.f); }

	void TestAxes()
	{
		const double Pi = 3.141592653589793;
		for (double Heading : {0., 0.7, 1.6, 3.0}) for (double Pitch : {-0.5, 0., 0.4})
		{
			const ApexAir::FAxis F{std::cos(Pitch) * std::cos(Heading), std::cos(Pitch) * std::sin(Heading), std::sin(Pitch)};
			const auto A = ApexAir::MakeAxisFrame(F);
			Check(A.bValid && Close(ApexAir::Dot(F, A.Pitch), 0.) && Close(ApexAir::Dot(F, A.Yaw), 0.), "pitch/yaw never act about the roll axis");
			Check(Close(ApexAir::Dot(A.Pitch, A.Yaw), 0.) && Close(ApexAir::Dot(A.Pitch, A.Pitch), 1.) && Close(ApexAir::Dot(A.Yaw, A.Yaw), 1.), "orthonormal air frame");
			Check(A.Yaw.Z > 0. && Close(A.Pitch.Z, 0.), "heading axis stays up through shell inversion");
			for (double BankDeg : {0., 90., 180., 270.})
			{
				// Rotate the shell's right/up axes, not the forward direction.
				const double B = BankDeg * Pi / 180.;
				const ApexAir::FAxis ShellUp{A.Yaw.X * std::cos(B) - A.Pitch.X * std::sin(B),
					A.Yaw.Y * std::cos(B) - A.Pitch.Y * std::sin(B),
					A.Yaw.Z * std::cos(B) - A.Pitch.Z * std::sin(B)};
				Check(Close(ApexAir::Dot(ShellUp, A.Yaw), std::cos(B)) && A.Yaw.Z > 0.,
					"stable yaw doesn't become pitch or flip with rolled shell");
			}
		}
		Check(!ApexAir::MakeAxisFrame({0., 0., 1.}).bValid, "vertical orientation uses damping fallback");
		Check(!ApexAir::MakeAxisFrame({0., 0., -1.}).bValid, "downward vertical orientation uses damping fallback");
	}
	void TestInputs()
	{
		const auto Manual = ApexAir::Roll(1.f, 0.f, 0.f, 0.f, false, false);
		Check(Manual.Acceleration > 0.f && Manual.bRollManeuver, "direct roll input");
		const auto Counter = ApexAir::Roll(-1.f, 250.f, -110.f, 110.f, true, true);
		Check(Counter.Acceleration < 0.f && !Counter.bRampMomentum, "opposite stick takes ownership from the ramp");
		const auto Released = ApexAir::Roll(0.f, 300.f, -100.f, 100.f, false, true);
		Check(Released.Acceleration < 0.f && !Released.bRampMomentum, "released manual roll brakes; never forces completion");
		Check(!ApexAir::SteeringArmed(true, true, 0.f), "rolling disarms yaw even on neutral");
		Check(!ApexAir::SteeringArmed(false, false, 1.f), "held steer after roll cannot start accidental flat spin");
		Check(ApexAir::SteeringArmed(false, false, 0.f), "neutral re-arms steering");
		Check(ApexAir::SteeringArmed(true, false, 1.f), "fresh steer can intentionally flat spin");
		Check(Close(ApexAir::YawAcceleration(1.f, 0.f, 190.f, true), 0.f), "no yaw target during barrel roll");
		Check(ApexAir::YawAcceleration(0.f, 120.f, 0.f, true) < 0.f, "unwanted yaw is damped");
		Check(ApexAir::YawAcceleration(1.f, 0.f, 0.f, false) > 0.f, "flat spin input remains");
		Check(ApexAir::PitchAcceleration(5.f, 0.f, 100.f, true) < 0.f, "excessive pitch is damped during roll");
		Check(Close(ApexAir::ImpactBlend(.1f, 1.f, false, false, false), 0.f), "no landing correction on ascent");
		Check(Close(ApexAir::ImpactBlend(.1f, 1.f, true, true, false), 0.f), "no landing correction while input held");
		Check(Close(ApexAir::ImpactBlend(.1f, 1.f, true, false, true), 0.f), "no landing correction during fast ramp spin");
		Check(Close(ApexAir::ImpactBlend(.1f, -.5f, true, false, false), 0.f), "inversion stays a failed landing, not a snap");
		Check(ApexAir::ImpactBlend(.3f, .9f, true, false, false) > 0.f, "small late error is helped");
		Check(Close(ApexAir::ImpactBlend(.1f, .45f, true, false, false), 0.f), "large attitude error is not auto-saved");
	}
	void TestMotion()
	{
		for (const float Hz : {30.f, 60.f, 120.f}) for (const float Sign : {-1.f, 1.f})
		{
			const float Dt = 1.f / Hz;
			float Angle = 100.f * Sign, Rate = 300.f * Sign;
			bool bRoll = true;
			for (int i = 0; i < (int)Hz; ++i)
			{
				const auto R = ApexAir::Roll(0.f, Rate, Bank(Angle), Angle, false, bRoll);
				Check(R.Acceleration * Rate <= 1.e-3f, "released manual roll does not add forward momentum");
				bRoll = R.bRollManeuver;
				Rate += (R.Acceleration - ApexAir::BodyAngularDamping * Rate) * Dt;
				Angle += Rate * Dt;
			}
			Check(std::abs(Angle) < 190.f && std::abs(Rate) < 10.f, "early release can leave a failed partial roll");
			for (const float Flight : {1.35f, 2.2f, 3.6f})
			{
				float Turned = 0.f;
				Angle = 25.f * Sign;
				Rate = (335.f / ApexAir::EffectiveSpinTime(Flight)) * Sign;
				bool bCarry = true;
				bRoll = true;
				for (int i = 0; i < (int)(Flight * Hz); ++i)
				{
					const auto R = ApexAir::Roll(0.f, Rate, Bank(Angle), Turned, bCarry, bRoll);
					if (bCarry) { Check(R.Acceleration * Rate <= 1.e-3f, "ramp never accelerates existing spin in flight"); }
					bCarry = R.bRampMomentum;
					bRoll = R.bRollManeuver;
					Rate += (R.Acceleration - ApexAir::BodyAngularDamping * Rate) * Dt;
					Turned += Rate * Dt; Angle += Rate * Dt;
				}
				Check(std::abs(Angle - 360.f * Sign) < 25.f && std::abs(Rate) < 125.f,
					"nominal damped ramp kick reaches a near-upright pass with no completion motor");
				Check(ApexAir::NearCompleteRoll(Turned, -25.f * Sign, true),
					"physical roll plus lip bank earns a provisional completion");
			}
		}
	}
	void TestRewards()
	{
		float Two = 730.f;
		Check(ApexAir::ConsumeFullTurns(Two) == 2 && Close(Two, 10.f), "two real complete turns count twice");
		Check(ApexAir::ConsumeFullTurns(Two) == 0, "completed turns cannot be counted again");
		float Reverse = -725.f;
		Check(ApexAir::ConsumeFullTurns(Reverse) == 2 && Close(Reverse, -5.f), "repeat opposite-direction turns count");
		float Partial = 290.f;
		Check(ApexAir::ConsumeFullTurns(Partial) == 0 && Close(Partial, 290.f), "partial turn has no full-turn credit");
		Check(!ApexAir::NearCompleteRoll(270.f, -45.f, true), "270-degree roll is not completed by forgiveness");
		Check(!ApexAir::NearCompleteRoll(330.f, 25.f, true), "wrong-way lip bank is not credited");
		Check(!ApexAir::NearCompleteRoll(330.f, -25.f, false), "later/manual roll does not reuse first ramp bank");
		Check(ApexAir::NearCompleteRoll(330.f, -25.f, true), "small real first ramp bank counts once");
		Check(ApexAir::NearCompleteRoll(-355.f, 0.f, false), "near-full actual manual roll in either direction");
		using Result = ApexAir::ELandingResult;
		using Landing = ApexAir::FLanding;
		Check(Close(ApexAir::RollDelta(-0.5, std::sqrt(0.75)), 60.), "observe 60 degrees across a hitch");
		Check(Close(ApexAir::RollDelta(0.5, -std::sqrt(0.75)), 60.), "quaternion sign is immaterial");
		Check(Close(ApexAir::RollDelta(0., 0.), 0.), "singular swing gives no turn credit");
		float Flight = 0.f;
		for (int i = 0; i < 5; ++i)
		{
			const float Dt = i == 4 ? .055f : .033f;
			Flight += ApexAir::FlightInterval(Dt, std::min(Dt, 1.f / 30.f));
		}
		Check(Close(Flight, .187f), "hang time follows the observed game cadence");
		Check(Close(ApexAir::FlightInterval(.3f, 1.f / 30.f), 1.f / 30.f), "stall cannot inflate Big Air");
		Check(Close(ApexAir::FlightInterval(.01f, .01f), .01f), "slow motion uses game time");
		// First safe sample only starts observation. Verify exact payout step,
		// even when every interval exceeds the old 50 ms cutoff.
		for (const int Hz : {18, 19, 20, 30, 60, 120})
		{
			const float Dt = 1.f / Hz;
			const int Steps = (Hz * 18 + 99) / 100;
			Landing Steady{1}, Grazed{1};
			Grazed.Sample(Dt, 1, 1, 1, 0, false);
			Grazed.Sample(Dt, 0, 1, 1, 40, false);
			for (Landing* State : {&Steady, &Grazed})
			{
				for (int i = 0; i <= Steps; ++i)
				{
					const auto R = State->Sample(Dt, 2, .95f, .9f, 0, false);
					Check(R == (i == Steps ? Result::Reward : Result::Waiting), "exact steady or grazed reward step");
					Check(Close(State->Stable, i * std::min(Dt, .05f)), "bounded credit only between safe samples");
				}
				Check(State->Sample(Dt, 4, 1, 1, 0, false) == Result::Rejected, "no duplicate at any cadence");
			}

			Landing Lost{1}, Rebound{1}, Intermittent{1}, Repeated{1}, Stalled{1};
			for (int i = 0; i < Steps; ++i)
			{
				for (Landing* State : {&Lost, &Rebound, &Stalled})
				{
					State->Sample(Dt, 4, 1, 1, 0, false);
				}
			}
			Check(Lost.Sample(Dt, 0, 1, 1, 0, false) == Result::Rejected, "support lost on payout frame");
			Check(Rebound.Sample(Dt, 4, 1, 1, 201, false) == Result::Rejected, "rebound on payout frame");
			Check(Stalled.Sample(.12f, 4, 1, 1, 0, false) == Result::Waiting && Stalled.Stable == 0.f,
				"stall on payout frame clears observed time");
			for (int Wheels : {1, 0, 1, 0}) { Repeated.Sample(Dt, Wheels, 1, 1, 0, false); }
			Check(Repeated.Sample(Dt, 4, 1, 1, 0, false) == Result::Rejected, "second separation stays rejected");
			for (int i = 0; i < Hz && !Intermittent.Finished; ++i)
			{
				Check(Intermittent.Sample(Dt, i % 2 ? 1 : 4, 1, 1, 0, false) != Result::Reward,
					"alternating wheel support never builds stability");
			}
			Check(Intermittent.Finished && Intermittent.Stable == 0.f, "interrupted support times out");
		}
		Landing Isolated{1};
		for (int i = 0; i < 6; ++i) { Isolated.Sample(.033f, 4, 1, 1, 0, false); }
		Check(Isolated.Sample(.055f, 4, 1, 1, 0, false) == Result::Waiting && Close(Isolated.Stable, .165f),
			"isolated hitch cannot pay even just before threshold");
		Check(Isolated.Sample(.055f, 4, 1, 1, 0, false) == Result::Reward && Close(Isolated.Stable, .215f),
			"second slow sample credits one capped interval without backfill");
		for (float Duration : {.061f, .08f, .10f, .12f})
		{
			Landing Sparse{1};
			for (int i = 0; i < 10 && !Sparse.Finished; ++i)
			{
				Check(Sparse.Sample(Duration, 4, 1, 1, 0, false) != Result::Reward, "sparse samples cannot buy a reward");
			}
			Check(Sparse.Finished && Sparse.Stable == 0.f, "large repeated hitches consume grace");
		}
		// First eight suspension samples of the Canyon 25 m manual drop. A
		// 55 ms frame erased progress every fifth tick despite continuous support.
		Landing Canyon{1};
		const int Contact[] = {2, 3, 3, 4, 3, 3, 3, 4};
		const float Rebound[] = {26.6f, 1.f, 19.2f, 28.5f, 43.9f, 34.7f, 6.5f, -24.2f};
		for (int i = 0; i < 8; ++i)
		{
			const auto R = Canyon.Sample(i == 4 ? .055f : .033f, Contact[i], .983f, 1.f, Rebound[i], false);
			Check(R == (i == 7 ? Result::Reward : Result::Waiting), "Canyon hitch payout timing");
			if (i == 4) { Check(Close(Canyon.Stable, .099f), "unobserved interval adds no stability"); }
		}
		Check(Close(Canyon.Stable, .198f) && Close(Canyon.Age, .253f), "grace includes skipped frame");
		for (int Phase = 0; Phase < 5; ++Phase)
		{
			Landing Clean{1}, Graze{1};
			Graze.Sample(.033f, 1, 1, 1, 0, false);
			Graze.Sample(.033f, 0, 1, 1, 40, false);
			for (auto* State : {&Clean, &Graze})
			{
				auto R = Result::Waiting;
				for (int i = 0; i < 16 && R == Result::Waiting; ++i)
				{
					R = State->Sample((i + Phase) % 5 == 4 ? .055f : .033f, 4, 1, 1, 0, false);
				}
				Check(R == Result::Reward && Close(State->Stable, .198f), "all cadence phases require six measured intervals");
			}
		}
		for (int Wheels : {0, 1, 4})
		{
			Landing Unsafe{1};
			for (int i = 0; i < 6; ++i) { Unsafe.Sample(.033f, 4, 1, 1, 0, false); }
			const auto R = Unsafe.Sample(.055f, Wheels, 1, 1, Wheels == 4 ? 230.f : 0.f, false);
			Check(Wheels == 1 ? R == Result::Waiting && Unsafe.Stable == 0.f : R == Result::Rejected,
				"bad contact or rebound during a hitch still breaks stability");
		}
		Landing DelayedReturn{1};
		DelayedReturn.Sample(.033f, 1, 1, 1, 0, false);
		DelayedReturn.Sample(.033f, 0, 1, 1, 0, false);
		Check(DelayedReturn.Sample(.12f, 4, 1, 1, 0, false) == Result::Rejected,
			"the gap includes time before the returning contact");
		Landing Stall{1};
		for (int i = 0; i < 6; ++i) { Stall.Sample(.033f, 4, 1, 1, 0, false); }
		Check(Stall.Sample(.16f, 4, 1, 1, 0, false) == Result::Waiting && Stall.Stable == 0.f,
			"long stall discards prior observations");
		for (const float Hz : {30.f, 60.f, 120.f})
		{
			const float Dt = 1.f / Hz;
			auto Settle = [Dt](Landing& State, int Wheels = 4) {
				auto Outcome = Result::Waiting;
				for (int i = 0; i < 100 && Outcome == Result::Waiting; ++i)
				{
					Outcome = State.Sample(Dt, Wheels, .95f, .9f, 0.f, false);
				}
				return Outcome;
			};
			Landing Clean{2};
			Check(Settle(Clean) == Result::Reward && Clean.Stable >= ApexAir::LandingStable &&
				Clean.Turns == 2 && Clean.Age <= ApexAir::LandingGrace, "clean repeat landing");
			Check(Settle(Clean) == Result::Rejected, "no double payout");
			Landing Graze{1};
			Check(Graze.Sample(Dt, 1, 1, 1, 0, false) == Result::Waiting, "one wheel starts observation");
			Check(Graze.Sample(Dt, 0, 1, 1, 40, false) == Result::Waiting, "clean graze retained");
			Check(Settle(Graze) == Result::Reward && Graze.Stable >= .18f, "graze then stable earns once");
			// At each cadence the one-wheel phase and the single gap each last
			// exactly 100 ms. Perturb only the final interval of either phase.
			auto Boundary = [Dt, Hz, &Settle](float ExtraContact, float ExtraGap) {
				Landing State{1};
				const int Steps = static_cast<int>(Hz) / 10;
				for (int i = 0; i < Steps; ++i) { State.Sample(Dt, 1, 1, 1, 0, false); }
				State.Sample(Dt + ExtraContact, 0, 1, 1, 0, false);
				for (int i = 1; i < Steps; ++i) { State.Sample(Dt, 0, 1, 1, 0, false); }
				State.Sample(Dt + ExtraGap, 4, 1, 1, 0, false);
				return Settle(State);
			};
			Check(Boundary(0.f, 0.f) == Result::Reward, "inclusive 100 ms graze and gap");
			Check(Boundary(0.f, 1.e-6f) == Result::Rejected, "gap one microsecond over limit");
			Check(Boundary(1.e-6f, 0.f) == Result::Rejected, "graze one microsecond over limit");
			Landing PartialFlight{};
			Check(Settle(PartialFlight) == Result::Rejected, "stable landing cannot complete partial trick");
			Landing One{1};
			Check(Settle(One, 1) == Result::Rejected, "one wheel never pays");
			for (const int Wheels : {1, 2, 4})
			{
				Landing Bounce{1};
				Bounce.Sample(Dt, Wheels, 1, 1, 0, false);
				Bounce.Sample(Dt, 0, 1, 1, Wheels == 1 ? 250.f : 10.f, false);
				Check(Settle(Bounce) == Result::Rejected, "hard rebound or loss after two wheels");
			}
			Landing Twice{1};
			for (int W : {1, 0, 1, 0}) { Twice.Sample(Dt, W, 1, 1, 0, false); }
			Check(Settle(Twice) == Result::Rejected, "repeated separation");
			Landing Gap{1};
			Gap.Sample(Dt, 1, 1, 1, 0, false);
			Gap.Sample(.12f, 0, 1, 1, 0, false);
			Check(Settle(Gap) == Result::Rejected, "extended gap cannot pass");
			for (const float Up : {-1.f, .4f, .95f})
			{
				Landing Failed{1};
				Failed.Sample(Dt, 1, Up, Up > .5f ? -.9f : .95f, 0, false);
				Check(Settle(Failed) == Result::Rejected, "roof, side or backwards contact");
			}
			Landing Wreck{1};
			Wreck.Sample(Dt, 2, 1, 1, 0, true);
			Check(Settle(Wreck) == Result::Rejected, "wreck/righting cannot recover a bonus");
			Landing Impact{1};
			Impact.Reject();
			Check(Settle(Impact) == Result::Rejected, "body-first impact latched");
			Landing Hitch{1};
			Hitch.Sample(.3f, 2, 1, 1, 0, false);
			Check(Hitch.Sample(.2f, 2, 1, 1, 0, false) == Result::Waiting && Hitch.Stable == 0.f,
				"hitch consumes grace without proving stability");
			Check(Settle(Hitch) == Result::Reward, "sufficient subsequent observed contact");
			Landing Late{1};
			Late.Sample(Dt, 2, 1, 1, 0, false);
			Late.Sample(.28f, 2, 1, 1, 0, false);
			Check(Settle(Late) == Result::Rejected, "crossing grace cannot pay on the same tick");
		}
	}
}
int main()
{
	TestAxes(); TestInputs(); TestMotion(); TestRewards();
	std::cout << "PASS " << Checks << " air-axis, rate, synthetic integration and landing assertions\n";
}
