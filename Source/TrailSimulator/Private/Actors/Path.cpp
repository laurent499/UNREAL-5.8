// All Rights Reserved

#include "TrailSimulator/Public/Actors/Path.h"
#include "TemplateSubsystem.h"
#include "BroadcastCaptureSubsystem.h"
#include "CesiumFlyToComponent.h"
#include "CesiumGeoreference.h"
#include "CesiumGlobeAnchorComponent.h"
#include "CesiumOriginShiftComponent.h"
#include "SettingsSubsystem.h"
#include "ControlPresetSubsystem.h"
#include "RaceSubsystem.h"
#include "CheckpointSubsystem.h"
#include "CineCameraComponent.h"
#include "LoadingStatusSubsystem.h"
#include "OWLCaptureComponent.h"
#include "WeatherSubsystem.h"
#include "PathSubsystem.h"
#include "WorldUtils.h"
#include "Actors/Checkpoint.h"
#include "Components/SplineComponent.h"
#include "Components/SplineMeshComponent.h"
#include "Components/PathSegmentsComponent.h"
#include "EnhancedPlayerInput.h"
#include "InputAction.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "Actors/Km.h"
#include "Actors/Generic/Checkpoint_Generic.h"
#include "Actors/GTWS/Checkpoint_GTWS.h"
#include "Actors/UTMB/Checkpoint_UTMB.h"
#include "Actors/Generic/Km_Generic.h"
#include "Actors/GTWS/Km_GTWS.h"
#include "Actors/Nike/Checkpoint_Nike.h"
#include "Actors/Nike/Km_Nike.h"
#include "Actors/UTMB/Km_UTMB.h"
#include "GameFramework/SpringArmComponent.h"
#include "Kismet/GameplayStatics.h"
#include "Materials/MaterialParameterCollection.h"
#include "Materials/MaterialParameterCollectionInstance.h"
#include "Materials/MaterialInterface.h"
#include "WorldAmbienceSubsystem.h"
#include "Cesium3DTileset.h"
#include "CesiumSampleHeightResult.h"
#include "EngineUtils.h"
#include "HAL/IConsoleManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/MemoryReader.h"
#include "Serialization/MemoryWriter.h"
#include "HAL/IConsoleManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

#include "GeoidGrid.h"

// -------------------- Glow jour / nuit
/**
 * Le materiau du trace compense deja l'exposition (EyeAdaptationInverse) : sans dosage, la ligne garde le meme
 * eclat a l'ecran, noyee dans un decor clair le jour et eblouissante sur un decor noir la nuit.
 * La valeur regie (glow, pulse glow) est multipliee par un gain qui glisse du jour a la nuit avec
 * UWorldAmbienceSubsystem::Night. Reglable a chaud a la console.
 */
namespace PathGlow
{
	static TAutoConsoleVariable<int32> CVarAuto(TEXT("ts.Glow.Auto"), 1, TEXT("Dosage automatique jour/nuit du glow et du pulse du trace (0 = valeurs regie brutes)"));
	static TAutoConsoleVariable<float> CVarGlowDay(TEXT("ts.Glow.DayGain"), 1.5f, TEXT("Multiplicateur du glow du trace en plein jour"));
	static TAutoConsoleVariable<float> CVarGlowNight(TEXT("ts.Glow.NightGain"), 0.4f, TEXT("Multiplicateur du glow du trace en nuit noire"));
	static TAutoConsoleVariable<float> CVarPulseDay(TEXT("ts.Glow.PulseDayGain"), 1.5f, TEXT("Multiplicateur du pulse glow en plein jour"));
	static TAutoConsoleVariable<float> CVarPulseNight(TEXT("ts.Glow.PulseNightGain"), 0.4f, TEXT("Multiplicateur du pulse glow en nuit noire"));

	/** Derniere valeur pulse glow demandee par la regie (-1 : defaut de MPC_Trail) */
	static float PulseBase = -1.f;
	/** Composants mis a jour par passage : etale la reecriture du trace sur plusieurs images */
	constexpr int32 MeshesPerStep = 300;

	static float Gain(const UWorld* World, bool bPulse)
	{
		if (CVarAuto.GetValueOnGameThread() == 0) return 1.f;
		const UWorldAmbienceSubsystem* Ambience = World ? World->GetSubsystem<UWorldAmbienceSubsystem>() : nullptr;
		const float Night = Ambience ? Ambience->GetState().Night : 0.f;
		return bPulse
			? FMath::Lerp(CVarPulseDay.GetValueOnGameThread(), CVarPulseNight.GetValueOnGameThread(), Night)
			: FMath::Lerp(CVarGlowDay.GetValueOnGameThread(), CVarGlowNight.GetValueOnGameThread(), Night);
	}
}

// -------------------- Style du trace
/**
 * Rendu choisi dans le template regie de la course (section "trail") :
 * classic = materiaux du maillage SM_Cylindre_1x1 (M_MasterPC + M_Glow), tube = tube plein sans disques aux jonctions,
 * filament = brins tresses. Les deux derniers posent M_GlowFilament sur les deux couches du tube et passent leurs
 * reglages en donnees de primitive 19..25. ts.Path.Style force un style a la console (-1 = template).
 */
namespace PathStyle
{
	static TAutoConsoleVariable<int32> CVarStyle(TEXT("ts.Path.Style"), -1, TEXT("Style du trace : -1 = template regie, 0 = classique, 1 = tube plein, 2 = filaments"));

	static UMaterialInterface* FilamentMaterial()
	{
		static TSoftObjectPtr<UMaterialInterface> Ptr(FSoftObjectPath(TEXT("/Game/LTVContent/Materials/Masters/M_GlowFilament.M_GlowFilament")));
		return Ptr.LoadSynchronous();
	}

	/** 0 classique, 1 tube, 2 filaments. */
	static int32 StyleIndex(const FTrailTemplateTrail& Trail)
	{
		const int32 Forced = CVarStyle.GetValueOnGameThread();
		if (Forced >= 0) return FMath::Min(Forced, 2);
		if (Trail.Style.Equals(TEXT("filament"), ESearchCase::IgnoreCase)) return 2;
		if (Trail.Style.Equals(TEXT("tube"), ESearchCase::IgnoreCase)) return 1;
		return 0;
	}

	/** Empreinte des reglages : le trace n'est reecrit que quand elle change. */
	static uint32 Hash(int32 Style, const FTrailTemplateTrail& T)
	{
		uint32 H = GetTypeHash(Style);
		for (const float V : { T.StrandWidth, T.StrandWave, T.StrandSpeed, T.StrandGain, T.Core, T.MinPx }) H = HashCombine(H, GetTypeHash(V));
		return H;
	}
}

// -------------------- Geometry helpers
static float DistPointSegment3D(const FVector& P, const FVector& A, const FVector& B)
{
	const FVector AB = B - A;
	const float AB2 = AB.SizeSquared();
	if (AB2 <= KINDA_SMALL_NUMBER) return FVector::Dist(P, A);

	const float T = FMath::Clamp(FVector::DotProduct(P - A, AB) / AB2, 0.f, 1.f);
	return FVector::Dist(P, A + T * AB);
}

// -------------------- RDP on [First..Last]
static void RDP_Keep(const TArray<FVector>& Pts, int32 First, int32 Last, float EpsCm, TArray<bool>& bKeep)
{
	float MaxD = -1.f; int32 MaxI = INDEX_NONE;
	for (int32 i = First + 1; i < Last; ++i)
	{
		const float D = DistPointSegment3D(Pts[i], Pts[First], Pts[Last]);
		if (D > MaxD) { MaxD = D; MaxI = i; }
	}
	if (MaxI != INDEX_NONE && MaxD > EpsCm)
	{
		bKeep[MaxI] = true;
		RDP_Keep(Pts, First, MaxI, EpsCm, bKeep);
		RDP_Keep(Pts, MaxI, Last, EpsCm, bKeep);
	}
}

// -------------------- Constrained RDP: keep all LockedIndices
static TArray<int32> SimplifyRDP_Constrained(const TArray<FVector>& Pts, float EpsCm, TArray<int32> LockedIndices)
{
	TArray<int32> Keep;
	if (Pts.Num() < 2) return Keep;

	LockedIndices.AddUnique(0);
	LockedIndices.AddUnique(Pts.Num() - 1);
	LockedIndices.Sort();

	TArray<bool> bKeep;
	bKeep.Init(false, Pts.Num());
	for (int32 Idx : LockedIndices)
		if (Pts.IsValidIndex(Idx))
			bKeep[Idx] = true;

	for (int32 k = 0; k < LockedIndices.Num() - 1; ++k)
	{
		const int32 A = LockedIndices[k];
		const int32 B = LockedIndices[k + 1];
		if (B - A >= 2)
			RDP_Keep(Pts, A, B, EpsCm, bKeep);
	}

	for (int32 i = 0; i < Pts.Num(); ++i)
		if (bKeep[i])
			Keep.Add(i);

	return Keep;
}

// -------------------- Main: build simplified rail, preserving remarkable points
void BuildSimplifiedRailLocked(
	USplineComponent* Source,
	USplineComponent* Rail,
	float ToleranceMeters,                 // ex: 100.f → facteur de simplification
	const TArray<FVector>& RemarkableWorldPoints,
	float SampleStepMeters = 10.f          // ex: 10m (≈ epsilon/10)
)
{
	if (!Source || !Rail) return;

	const float EpsCm  = ToleranceMeters * 100.f;          // 100m -> 10 000cm
	const float StepCm = FMath::Max(100.f, SampleStepMeters * 100.f);

	// 1) Convert remarkable world points -> distances along Source spline (projection)
	TArray<float> LockedDistances;
	LockedDistances.Reserve(RemarkableWorldPoints.Num());
	for (const FVector& WP : RemarkableWorldPoints)
	{
		const float Key  = Source->FindInputKeyClosestToWorldLocation(WP);
		const float Dist = Source->GetDistanceAlongSplineAtSplineInputKey(Key);
		LockedDistances.Add(Dist);
	}

	// 2) Build sample distances: fixed step + locked distances
	const float Len = Source->GetSplineLength();
	TArray<float> SampleDists;
	for (float d = 0.f; d < Len; d += StepCm) SampleDists.Add(d);
	SampleDists.Add(Len);
	for (float d : LockedDistances) SampleDists.Add(FMath::Clamp(d, 0.f, Len));

	SampleDists.Sort();
	// unique (1cm tolerance)
	{
		TArray<float> Unique;
		const float Tol = 1.f;
		for (float d : SampleDists)
			if (Unique.Num() == 0 || FMath::Abs(Unique.Last() - d) > Tol)
				Unique.Add(d);
		SampleDists = MoveTemp(Unique);
	}

	// 3) Sample positions
	TArray<FVector> Samples;
	Samples.Reserve(SampleDists.Num());
	for (float d : SampleDists)
	{
		Samples.Add(Source->GetLocationAtDistanceAlongSpline(d, ESplineCoordinateSpace::World));
	}

	// 4) Map locked distances -> locked indices in Samples (nearest)
	TArray<int32> LockedIndices;
	LockedIndices.Reserve(LockedDistances.Num());
	for (float LockD : LockedDistances)
	{
		int32 BestIdx = 0;
		float BestAbs = FLT_MAX;
		for (int32 i = 0; i < SampleDists.Num(); ++i)
		{
			const float Abs = FMath::Abs(SampleDists[i] - LockD);
			if (Abs < BestAbs) { BestAbs = Abs; BestIdx = i; }
		}
		LockedIndices.AddUnique(BestIdx);
	}

	// 5) Constrained simplification
	const TArray<int32> KeepIdx = SimplifyRDP_Constrained(Samples, EpsCm, LockedIndices);

	// 6) Rebuild rail spline
	Rail->ClearSplinePoints(false);
	for (int32 i = 0; i < KeepIdx.Num(); ++i)
	{
		Rail->AddSplinePoint(Samples[KeepIdx[i]], ESplineCoordinateSpace::World, false);
		Rail->SetSplinePointType(i, ESplinePointType::Curve, false);
		// Rail->SetSplinePointType(i, ESplinePointType::CurveClamped, false);
	}
	Rail->SetClosedLoop(Source->IsClosedLoop(), false);
	Rail->UpdateSpline();
}

// -------------------- Survol : suivi anticipatif du rail
/**
 * La camera ne suit plus la tangente instantanee du rail (saccade dans les virages serres, tangage qui suit
 * chaque pente) : elle vise un point moyen en avance sur le trace et s'eloigne quand le trace se replie
 * (epingle, demi-tour) pour garder les deux branches dans le cadre. Le rail lui-meme est lisse (moyenne
 * glissante), la vitesse ralentit dans les demi-tours, position et visee sont lissees depuis l'image precedente.
 * Pendant le survol, le pad pilote la camera (le pawn ne recoit plus ses entrees) :
 * gachettes = monter / descendre, LB / RB = zoom, X / B = vitesse, boutons speciaux = remise a zero.
 * Les reglages ts.Fly.* sont envoyes par la regie (onglet Flyover, commun a toutes les courses).
 */
namespace PathFly
{
	static TAutoConsoleVariable<float> CVarSpeed(TEXT("ts.Fly.SpeedMps"), 100.f, TEXT("Survol : vitesse le long du trace (m/s)"));
	static TAutoConsoleVariable<float> CVarLead(TEXT("ts.Fly.LeadM"), 800.f, TEXT("Survol : distance d'anticipation sur le trace (m)"));
	static TAutoConsoleVariable<float> CVarBack(TEXT("ts.Fly.BackM"), 130.f, TEXT("Survol : recul de la camera derriere le point suivi (m)"));
	static TAutoConsoleVariable<float> CVarHeight(TEXT("ts.Fly.HeightM"), 120.f, TEXT("Survol : hauteur de la camera au-dessus du point suivi (m)"));
	static TAutoConsoleVariable<float> CVarZoomOut(TEXT("ts.Fly.TightZoomOut"), 1.8f, TEXT("Survol : facteur de recul dans un demi-tour (1 = aucun)"));
	static TAutoConsoleVariable<float> CVarTightSlow(TEXT("ts.Fly.TightSlow"), 0.7f, TEXT("Survol : facteur de vitesse dans un demi-tour (1 = aucun ralenti)"));
	static TAutoConsoleVariable<float> CVarUTurnRatio(TEXT("ts.Fly.UTurnRatio"), 0.35f, TEXT("Survol : rapport corde/longueur considere comme un demi-tour complet"));
	static TAutoConsoleVariable<float> CVarPosTau(TEXT("ts.Fly.PosSmoothSec"), 1.2f, TEXT("Survol : temps de lissage de la position (s)"));
	static TAutoConsoleVariable<float> CVarRotTau(TEXT("ts.Fly.RotSmoothSec"), 1.0f, TEXT("Survol : temps de lissage de la visee (s)"));
	static TAutoConsoleVariable<float> CVarRailSmooth(TEXT("ts.Fly.RailSmoothM"), 250.f, TEXT("Survol : lissage du rail (m, 0 = ancien rail simplifie). Pris en compte au prochain depart"));
	static TAutoConsoleVariable<float> CVarPadHeight(TEXT("ts.Fly.PadHeightMps"), 80.f, TEXT("Survol : vitesse de montee / descente au pad (m/s)"));
	static TAutoConsoleVariable<float> CVarPadZoom(TEXT("ts.Fly.PadZoomRate"), 0.8f, TEXT("Survol : vitesse du zoom au pad (facteur par seconde, logarithmique)"));
	static TAutoConsoleVariable<float> CVarPadSpeedStep(TEXT("ts.Fly.PadSpeedStep"), 1.25f, TEXT("Survol : facteur de vitesse par appui sur X / B"));

	constexpr int32 AheadSamples = 4;

	/** Etat du survol en cours : une seule camera de survol est a l'antenne a la fois */
	struct FState
	{
		float SpeedMult = 1.f;		// X / B
		float ZoomMult = 1.f;		// LB / RB, multiplie recul et hauteur
		float HeightM = 0.f;		// gachettes, ajoute a la hauteur
		float Tight = 0.f;			// repli du trace, lisse (ralenti dans les demi-tours)
		bool bSpeedUpHeld = false;
		bool bSpeedDownHeld = false;
	};
	static FState State;

	/** Part a rattraper cette image pour un lissage de constante Tau (independant de la cadence) */
	static float Alpha(float DeltaTime, float Tau)
	{
		return (DeltaTime <= 0.f || Tau <= KINDA_SMALL_NUMBER) ? 1.f : 1.f - FMath::Exp(-DeltaTime / Tau);
	}

	static FInputActionValue ActionValue(const UEnhancedPlayerInput* Input, const TCHAR* Name)
	{
		static TMap<FString, TWeakObjectPtr<const UInputAction>> Actions;
		TWeakObjectPtr<const UInputAction>* Found = Actions.Find(Name);
		if (!Found)
		{
			const UInputAction* Loaded = LoadObject<UInputAction>(nullptr,
				*FString::Printf(TEXT("/Game/LTVContent/Inputs/Actions/%s.%s"), Name, Name));
			Found = &Actions.Add(FString(Name), TWeakObjectPtr<const UInputAction>(Loaded));
		}
		return Found->IsValid() ? Input->GetActionValue(Found->Get()) : FInputActionValue();
	}

	/** Memes actions que le pawn (IMC_Moves), lues directement : aucun binding a ajouter */
	static void ReadPad(const UWorld* World, float DeltaTime)
	{
		const APlayerController* PC = World ? World->GetFirstPlayerController() : nullptr;
		const UEnhancedPlayerInput* Input = PC ? Cast<UEnhancedPlayerInput>(PC->PlayerInput) : nullptr;
		if (!Input) return;

		// Axe Z de IA_Moves : positif descend avec le pawn mais monte ici. Garde tel quel avec les commandes
		// d'origine ; avec un preset de la regie, "monter" monte aussi en survol.
		const UGameInstance* GI = World->GetGameInstance();
		const UControlPresetSubsystem* Presets = GI ? GI->GetSubsystem<UControlPresetSubsystem>() : nullptr;
		const float HeightSign = Presets && !Presets->IsNative() ? -1.f : 1.f;
		const float Height = CVarHeight.GetValueOnGameThread();
		State.HeightM = FMath::Clamp(State.HeightM + HeightSign * ActionValue(Input, TEXT("IA_Moves")).Get<FVector>().Z * CVarPadHeight.GetValueOnGameThread() * DeltaTime,
			-0.8f * Height, 20.f * FMath::Max(Height, 100.f));

		// LB / RB : RB (+1) rapproche
		State.ZoomMult = FMath::Clamp(State.ZoomMult * FMath::Exp(-ActionValue(Input, TEXT("IA_Zoom")).Get<float>() * CVarPadZoom.GetValueOnGameThread() * DeltaTime), 0.25f, 5.f);

		// X / B : un cran par appui
		const float Step = FMath::Max(1.01f, CVarPadSpeedStep.GetValueOnGameThread());
		const bool bUp = ActionValue(Input, TEXT("IA_SpeedUp")).Get<bool>();
		const bool bDown = ActionValue(Input, TEXT("IA_SpeedDown")).Get<bool>();
		if (bUp && !State.bSpeedUpHeld) State.SpeedMult *= Step;
		if (bDown && !State.bSpeedDownHeld) State.SpeedMult /= Step;
		State.SpeedMult = FMath::Clamp(State.SpeedMult, 0.05f, 20.f);
		State.bSpeedUpHeld = bUp;
		State.bSpeedDownHeld = bDown;

		if (ActionValue(Input, TEXT("IA_ResetZoom")).Get<bool>())
		{
			State.ZoomMult = 1.f;
			State.HeightM = 0.f;
		}
		if (ActionValue(Input, TEXT("IA_ResetSpeed")).Get<bool>())
		{
			State.SpeedMult = 1.f;
		}
	}

	static void ResetPad()
	{
		State = FState();
	}

	/**
	 * Rail de camera : trace reechantillonne puis moyenne glissante gaussienne. Les virages serres
	 * deviennent des courbes douces que la camera parcourt sans a-coup ; le cadrage vise le trace.
	 * Les deux extremites restent sur le depart et l'arrivee.
	 */
	static void BuildSmoothRail(USplineComponent* Source, USplineComponent* Rail, float SmoothM)
	{
		const float Len = Source->GetSplineLength();
		const float SigmaCm = SmoothM * 100.f;
		const float StepCm = FMath::Max(2500.f, SigmaCm / 3.f);
		const int32 Num = FMath::Max(2, FMath::CeilToInt(Len / StepCm) + 1);

		TArray<FVector> Raw;
		Raw.Reserve(Num);
		for (int32 i = 0; i < Num; ++i)
		{
			Raw.Add(Source->GetLocationAtDistanceAlongSpline(Len * i / (Num - 1), ESplineCoordinateSpace::World));
		}

		const float StepReal = Len / (Num - 1);
		const int32 Half = FMath::Max(1, FMath::CeilToInt(2.f * SigmaCm / FMath::Max(StepReal, 1.f)));
		Rail->ClearSplinePoints(false);
		for (int32 i = 0; i < Num; ++i)
		{
			FVector Sum = FVector::ZeroVector;
			double Weight = 0.0;
			if (i == 0 || i == Num - 1)
			{
				Sum = Raw[i];
				Weight = 1.0;
			}
			else
			{
				for (int32 k = FMath::Max(0, i - Half); k <= FMath::Min(Num - 1, i + Half); ++k)
				{
					const double D = (k - i) * StepReal / SigmaCm;
					const double W = FMath::Exp(-0.5 * D * D);
					Sum += Raw[k] * W;
					Weight += W;
				}
			}
			Rail->AddSplinePoint(Sum / Weight, ESplineCoordinateSpace::World, false);
			Rail->SetSplinePointType(i, ESplinePointType::Curve, false);
		}
		Rail->SetClosedLoop(false, false);
		Rail->UpdateSpline();
	}

	/** Rail lisse (ts.Fly.RailSmoothM > 0) ou ancien rail simplifie qui garde les checkpoints */
	static void BuildRail(USplineComponent* Source, USplineComponent* Rail, float ToleranceMeters,
		const TArray<FVector>& LockedPoints, float SampleStepMeters)
	{
		if (!Source || !Rail || Source->GetNumberOfSplinePoints() < 2) return;
		const float SmoothM = CVarRailSmooth.GetValueOnGameThread();
		if (SmoothM > 0.f)
		{
			BuildSmoothRail(Source, Rail, SmoothM);
		}
		else
		{
			BuildSimplifiedRailLocked(Source, Rail, ToleranceMeters, LockedPoints, SampleStepMeters);
		}
	}

	/** Pendant le survol le pad pilote la camera : le pawn ne doit plus bouger en coulisse */
	static void SetPawnInput(UWorld* World, bool bEnabled)
	{
		APlayerController* PC = World ? World->GetFirstPlayerController() : nullptr;
		APawn* Pawn = PC ? PC->GetPawn() : nullptr;
		if (!Pawn) return;
		if (bEnabled) Pawn->EnableInput(PC);
		else Pawn->DisableInput(PC);
	}
}

/**
 * @param Direction +1 en avant, -1 en arriere
 * @param DeltaTime 0 : place la camera sans lissage (depart, arret)
 * @return Repli du trace devant la camera : 0 en ligne droite, 1 dans un demi-tour
 */
static float FollowRail(USceneComponent* Arm, USceneComponent* Camera, USplineComponent* Rail,
	float DistanceCm, float Direction, float DeltaTime)
{
	if (!Arm || !Camera || !Rail) return 0.f;

	const float Len = Rail->GetSplineLength();
	const float LeadCm = FMath::Max(1000.f, PathFly::CVarLead.GetValueOnGameThread() * 100.f);
	auto At = [&](float Offset)
	{
		return Rail->GetLocationAtDistanceAlongSpline(FMath::Clamp(DistanceCm + Direction * Offset, 0.f, Len), ESplineCoordinateSpace::World);
	};
	auto Flat = [](const FVector& V) { return FVector(V.X, V.Y, 0.f); };

	// Fenetre du trace : un peu derriere, le point suivi, puis l'avance
	const FVector Pivot = At(0.f);
	const FVector Behind = At(-0.5f * LeadCm);
	FVector Ahead = FVector::ZeroVector;
	FVector End = Pivot;
	for (int32 i = 1; i <= PathFly::AheadSamples; ++i)
	{
		End = At(LeadCm * i / PathFly::AheadSamples);
		Ahead += End;
	}
	Ahead /= PathFly::AheadSamples;
	const FVector Window = (Behind + Pivot + Ahead * PathFly::AheadSamples) / (PathFly::AheadSamples + 2);

	// Repli du trace sur la fenetre : 0 en ligne droite, 1 dans un demi-tour
	const float Arc = FMath::Abs(FMath::Clamp(DistanceCm + Direction * LeadCm, 0.f, Len) - FMath::Clamp(DistanceCm - Direction * 0.5f * LeadCm, 0.f, Len));
	const float Straightness = Arc > 100.f ? FVector::Dist(Flat(Behind), Flat(End)) / Arc : 1.f;
	const float UTurn = FMath::Clamp(PathFly::CVarUTurnRatio.GetValueOnGameThread(), 0.f, 0.95f);
	const float Tight = FMath::Clamp((1.f - Straightness) / (1.f - UTurn), 0.f, 1.f);

	// Visee : point moyen en avance, glisse vers le centre du virage quand il se replie
	const FVector Aim = FMath::Lerp(Ahead, Window, Tight);
	FVector Heading = Flat(Aim - Pivot);
	if (Heading.Size() < 5000.f)
	{
		// Fin du rail ou visee trop proche : tangente du rail
		Heading += Flat(Rail->GetDirectionAtDistanceAlongSpline(FMath::Clamp(DistanceCm, 0.f, Len), ESplineCoordinateSpace::World)) * Direction * 5000.f;
	}
	Heading = Heading.GetSafeNormal();
	if (Heading.IsNearlyZero())
	{
		Heading = Flat(Camera->GetForwardVector()).GetSafeNormal();
	}

	// Recul et hauteur : reglages regie, agrandis dans les demi-tours, puis zoom et hauteur du pad
	const float Zoom = FMath::Lerp(1.f, FMath::Max(1.f, PathFly::CVarZoomOut.GetValueOnGameThread()), Tight) * PathFly::State.ZoomMult;
	const float BackM = PathFly::CVarBack.GetValueOnGameThread() * Zoom;
	const float HeightM = PathFly::CVarHeight.GetValueOnGameThread() * Zoom + PathFly::State.HeightM;
	const FVector DesiredOffset = (-Heading * BackM + FVector::UpVector * HeightM) * 100.f;

	// Lissage depuis l'image precedente : decalage camera / point suivi, puis visee
	const bool bSnap = DeltaTime <= 0.f;
	const FVector PrevOffset = Camera->GetComponentLocation() - Arm->GetComponentLocation();
	const FVector Offset = bSnap ? DesiredOffset : FMath::Lerp(PrevOffset, DesiredOffset, PathFly::Alpha(DeltaTime, PathFly::CVarPosTau.GetValueOnGameThread()));
	const FVector CamPos = Pivot + Offset;

	const FQuat DesiredRot = FRotationMatrix::MakeFromXZ(Aim - CamPos, FVector::UpVector).ToQuat();
	FRotator CamRot = (bSnap ? DesiredRot : FQuat::Slerp(Camera->GetComponentQuat(), DesiredRot, PathFly::Alpha(DeltaTime, PathFly::CVarRotTau.GetValueOnGameThread()))).Rotator();
	CamRot.Roll = 0.f;

	Arm->SetWorldLocationAndRotation(Pivot, FRotator(0.f, CamRot.Yaw, 0.f));
	Camera->SetWorldLocationAndRotation(CamPos, CamRot);
	return Tight;
}

double APath::GetGeoidUndulationM(double LonDeg, double LatDeg)
{
	return FGeoidGrid::UndulationM(LonDeg, LatDeg);
}

void APath::BuildSmoothCameraRail(USplineComponent* Source, USplineComponent* Rail, float SmoothM)
{
	if (!Source || !Rail || Source->GetNumberOfSplinePoints() < 2) return;
	PathFly::BuildSmoothRail(Source, Rail, FMath::Max(SmoothM, 1.f));
}

APath::APath()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bStartWithTickEnabled = false;
	SetActorEnableCollision(false);
	
	Root = CreateDefaultSubobject<USceneComponent>("RootComponent");
	SetRootComponent(Root);
	Root->SetComponentTickEnabled(false);
	
	// Regular path
	SplinePath = CreateDefaultSubobject<USplineComponent>(TEXT("SplinePath"));
	SplinePath->SetupAttachment(Root);
	SplinePath->SetComponentTickEnabled(false);
	SplinePath->SetGenerateOverlapEvents(false);
	SplinePath->ClearSplinePoints();
	
	// Slope path
	SlopePath = CreateDefaultSubobject<USplineComponent>(TEXT("SlopePath"));
	SlopePath->SetupAttachment(Root);
	SlopePath->SetComponentTickEnabled(false);
	SlopePath->SetGenerateOverlapEvents(false);
	SlopePath->ClearSplinePoints();
	
	// Travel path
	TravelPath = CreateDefaultSubobject<USplineComponent>(TEXT("TravelPath"));
	TravelPath->SetupAttachment(Root);
	TravelPath->SetComponentTickEnabled(false);
	TravelPath->SetGenerateOverlapEvents(false);
	TravelPath->ClearSplinePoints();
	
	SpringArmComponent = CreateDefaultSubobject<USpringArmComponent>(TEXT("SpringArmComponent"));
	SpringArmComponent->SetupAttachment(TravelPath);
	SpringArmComponent->SetComponentTickEnabled(false);
	SpringArmComponent->TargetArmLength = 4000.f;
	SpringArmComponent->SetRelativeRotation(FRotator(-45.f, 180.f, 0.f));
	SpringArmComponent->AddWorldOffset(FVector(0.f, 0.f, 3000.f));
	SpringArmComponent->SocketOffset = FVector(0.f, 0.f, 3000.f);
	SpringArmComponent->TargetOffset = FVector(0.f, 0.f, 13000.f);
	SpringArmComponent->bDoCollisionTest = true;
	
	CameraComponent = CreateDefaultSubobject<UCineCameraComponent>(TEXT("CineCameraComponent"));
	CameraComponent->SetupAttachment(SpringArmComponent);
	CameraComponent->SetRelativeRotation(FRotator(0.0f, 0.0f, 0.0f));
	CameraComponent->SetCurrentFocalLength(24.f);
	CameraComponent->Overscan = 1.0f;
	FCameraFilmbackSettings CameraFilmbackSettings = FCameraFilmbackSettings();
	CameraFilmbackSettings.SensorWidth = 23.76f;
	CameraFilmbackSettings.SensorHeight = 13.365f;
	CameraComponent->Filmback = CameraFilmbackSettings;
	
	FPlateCropSettings PlateCropSettings = FPlateCropSettings();
	PlateCropSettings.AspectRatio = 1.77f;
	CameraComponent->CropSettings = PlateCropSettings;
	
	FPostProcessSettings PostProcessSettings = FPostProcessSettings();
	PostProcessSettings.bOverride_AutoExposureMethod = 1;
	PostProcessSettings.AutoExposureMethod = EAutoExposureMethod::AEM_Histogram;
	PostProcessSettings.bOverride_AutoExposureBias = 1;
	PostProcessSettings.AutoExposureBias = 0.f;
	PostProcessSettings.bOverride_AutoExposureSpeedDown = 1;
	PostProcessSettings.AutoExposureSpeedDown = 100.f;
	PostProcessSettings.bOverride_AutoExposureSpeedUp = 1;
	PostProcessSettings.AutoExposureSpeedUp = 100.f;
	CameraComponent->PostProcessSettings = PostProcessSettings;
	
	OwlCapture = CreateDefaultSubobject<UOWLCaptureComponent>(TEXT("OwlCapture"));
	OwlCapture->SetupAttachment(CameraComponent);
	OwlCapture->SetRelativeTransform(FTransform::Identity);
	OwlCapture->bPauseRendering = true;
	OwlCapture->PrimaryComponentTick.bStartWithTickEnabled = false;
	OwlCapture->SetComponentTickEnabled(false);
	
	// Globe anchor
	GlobeAnchorComponent = CreateDefaultSubobject<UCesiumGlobeAnchorComponent>(TEXT("GlobeAnchorComponent"));
	GlobeAnchorComponent->SetAdjustOrientationForGlobeWhenMoving(true);
	Georeference = ACesiumGeoreference::GetDefaultGeoreference(GetWorld());
	GlobeAnchorComponent->SetGeoreference(Georeference);
	
	// Spline Static Mesh for Path & Slope
	ConstructorHelpers::FObjectFinder<UStaticMesh> SM(
		TEXT("/Game/LTVContent/Meshes/SM/Stack/newUTMB/SM_Cylindre_1x1.SM_Cylindre_1x1"));
	if (SM.Succeeded())
	{
		SplineStaticMesh = SM.Object;
	}
	
	// MPC
	ConstructorHelpers::FObjectFinder<UMaterialParameterCollection> MPCFinder(
		TEXT("/Game/LTVContent/Materials/Masters/MPC_Trail.MPC_Trail"));

	if (MPCFinder.Succeeded())
	{
		PulseMPC = MPCFinder.Object;
	}
}

void APath::BeginPlay()
{
	Super::BeginPlay();
	RaceSubsystem = FWorldUtils::GetGISubsystemOrLog<URaceSubsystem>(this, TEXT(__FUNCTION__), true);
	SettingsSubsystem = FWorldUtils::GetGISubsystemOrLog<USettingsSubsystem>(this, TEXT(__FUNCTION__), true);
	WeatherSubsystem = FWorldUtils::GetGISubsystemOrLog<UWeatherSubsystem>(this, TEXT(__FUNCTION__), true);
	LoadingSubsystem = FWorldUtils::GetGISubsystemOrLog<ULoadingStatusSubsystem>(this, TEXT(__FUNCTION__), true);
	PathSubsystem = FWorldUtils::GetGISubsystemOrLog<UPathSubsystem>(this, TEXT(__FUNCTION__), true);
	BroadCastSubsystem = FWorldUtils::GetWorldSubsystemOrLog<UBroadcastCaptureSubsystem>(this, TEXT(__FUNCTION__), false);
	CheckpointSubsystem = FWorldUtils::GetGISubsystemOrLog<UCheckpointSubsystem>(this, TEXT(__FUNCTION__), true);
	CheckpointSubsystem->OnCheckpointsDatasGathered.AddDynamic(this, &APath::HandleCheckpointsDatasGathered);
	
	DynaPawn = UGameplayStatics::GetPlayerPawn(GetWorld(), 0);

	// Glow jour / nuit : suit la nuit de UWorldAmbienceSubsystem et reecrit le trace par paquets quand le gain bouge de plus de 3 %
	PathGlow::PulseBase = -1.f;
	FTimerHandle GlowTimer;
	GetWorldTimerManager().SetTimer(GlowTimer, FTimerDelegate::CreateWeakLambda(this,
		[this, AppliedGlowGain = -1.f, AppliedGlowBase = -1.f, AppliedPulseGain = -1.f, Cursor = MAX_int32, AppliedStyleHash = 0u, StyledTotal = 0, StyleCursor = MAX_int32, TplSetup = FRaceSetup()]() mutable
		{
			const int32 Total = PathSplineMeshes.Num() + SlopeSplineMeshes.Num();
			if (Total == 0 || !SettingsSubsystem) return;

			// Style du trace (template regie) : reecrit materiaux et reglages par paquets quand ils changent
			// ou que le trace est reconstruit
			// (setup lu une seule fois : le trace existe, donc la course est connue de RaceSubsystem)
			if (TplSetup.raceId == 0 && RaceSubsystem) TplSetup = RaceSubsystem->GetRaceSetupById(RaceId);
			TOptional<FTrailTemplate> TplStorage;
			const FTrailTemplateTrail& Trail = UTemplateSubsystem::ResolveForRace(this, TplSetup, TplStorage).Trail;
			const int32 Style = PathStyle::StyleIndex(Trail);
			const uint32 StyleHash = PathStyle::Hash(Style, Trail);
			if (StyleHash != AppliedStyleHash || Total != StyledTotal)
			{
				AppliedStyleHash = StyleHash;
				StyledTotal = Total;
				StyleCursor = 0;
			}
			if (StyleCursor < Total)
			{
				UMaterialInterface* Mat = Style > 0 ? PathStyle::FilamentMaterial() : nullptr; // nullptr = materiaux du maillage
				for (const int32 End = FMath::Min(StyleCursor + PathGlow::MeshesPerStep, Total); StyleCursor < End; ++StyleCursor)
				{
					USplineMeshComponent* SMC = StyleCursor < PathSplineMeshes.Num() ? PathSplineMeshes[StyleCursor].Get() : SlopeSplineMeshes[StyleCursor - PathSplineMeshes.Num()].Get();
					if (!SMC) continue;
					for (int32 m = 0; m < SMC->GetNumMaterials(); ++m) SMC->SetMaterial(m, Mat);
					// M_GlowFilament grossit le tube de loin (largeur mini a l'ecran) : bornes elargies pour le culling
					SMC->SetBoundsScale(Mat ? 16.f : 1.f);
					if (Mat)
					{
						SMC->SetCustomPrimitiveDataFloat(19, Style == 2 ? 1.f : 0.f);
						SMC->SetCustomPrimitiveDataFloat(20, Trail.StrandWidth);
						SMC->SetCustomPrimitiveDataFloat(21, Trail.StrandWave);
						SMC->SetCustomPrimitiveDataFloat(22, Trail.StrandSpeed);
						SMC->SetCustomPrimitiveDataFloat(23, Trail.StrandGain);
						SMC->SetCustomPrimitiveDataFloat(24, Trail.Core);
						SMC->SetCustomPrimitiveDataFloat(25, Trail.MinPx);
					}
				}
			}

			if (UMaterialParameterCollection* MPC = PulseMPC.LoadSynchronous())
			{
				if (UMaterialParameterCollectionInstance* Inst = GetWorld()->GetParameterCollectionInstance(MPC))
				{
					if (PathGlow::PulseBase < 0.f)
					{
						// Pulse glow enregistre (commun a toutes les courses), sinon defaut de MPC_Trail
						const float Saved = SettingsSubsystem->GetTrailSettingsById(RaceId).PulseGlowValue;
						const FCollectionScalarParameter* Param = MPC->GetScalarParameterByName(TEXT("PulseIntensity"));
						PathGlow::PulseBase = Saved > 0.f ? Saved : (Param ? Param->DefaultValue : 0.f);
						AppliedPulseGain = -1.f;
					}
					const float PulseGain = PathGlow::Gain(GetWorld(), true);
					if (!FMath::IsNearlyEqual(PulseGain, AppliedPulseGain, 0.01f))
					{
						AppliedPulseGain = PulseGain;
						Inst->SetScalarParameterValue(TEXT("PulseIntensity"), PathGlow::PulseBase * PulseGain);
					}
				}
			}

			// Glow commun a toutes les courses : un reglage regie fait sur une course est repris ici par les autres traces
			const float Base = SettingsSubsystem->GetGlowById(RaceId);
			if (Base < 0.f) return;
			const float GlowGain = PathGlow::Gain(GetWorld(), false);
			if (Cursor >= Total && (Base != AppliedGlowBase || FMath::Abs(GlowGain - AppliedGlowGain) > 0.03f * FMath::Max(AppliedGlowGain, 0.1f)))
			{
				AppliedGlowBase = Base;
				AppliedGlowGain = GlowGain;
				Cursor = 0;
			}
			if (Cursor >= Total) return;

			const float Dosed = Base * AppliedGlowGain;
			for (const int32 End = FMath::Min(Cursor + PathGlow::MeshesPerStep, Total); Cursor < End; ++Cursor)
			{
				USplineMeshComponent* SMC = Cursor < PathSplineMeshes.Num() ? PathSplineMeshes[Cursor].Get() : SlopeSplineMeshes[Cursor - PathSplineMeshes.Num()].Get();
				if (SMC) SMC->SetCustomPrimitiveDataFloat(16, Dosed);
			}
		}), 0.1f, true);
}

/**
 * @brief Drawing the path
 * @note Méthode interne
 */


TSubclassOf<AActor> APath::GetCheckpointClassForRace(const FRaceSetup& RaceSetup) const
{
	const FString Base = UTemplateSubsystem::GetForRace(this, RaceSetup).Base;
	if (Base == TEXT("UTMB"))
	{
		return ACheckpoint_UTMB::StaticClass();
	}
	if (Base == TEXT("GTWS"))
	{
		return ACheckpoint_GTWS::StaticClass();
	}
	if (Base == TEXT("Nike"))
	{
		return ACheckpoint_Nike::StaticClass();
	}
	return ACheckpoint_Generic::StaticClass();
}


void APath::DrawPath(int64 RaceID, FRacePath RacePathDatas)
{
	DynaPawn = UGameplayStatics::GetPlayerPawn(this, 0);
	FlyComp = Cast<UCesiumFlyToComponent>(DynaPawn->GetComponentByClass(UCesiumFlyToComponent::StaticClass()));
	ShiftComp = Cast<UCesiumOriginShiftComponent>(DynaPawn->GetComponentByClass(UCesiumOriginShiftComponent::StaticClass()));
	
	RaceId = RaceID;
	const FName IdPath(*FString::Printf(TEXT("SpawnPath_%lld"), RaceId));
	// LoadingSubsystem->RegisterTask(IdPath, FText::FromString(FString::Printf(TEXT("Path %lld construction"), RaceID)));
	const FName IdKm(*FString::Printf(TEXT("BuildKms_%lld"), RaceID));
	LoadingSubsystem->RegisterTask(IdKm, FText::FromString(FString::Printf(TEXT("Kms %lld construction"), RaceID)));
	
	if (RacePathDatas.Points.Num() == 0)
	{
		LoadingSubsystem->Fail(IdPath, FText::FromString(FString::Printf(TEXT("Path %lld is empty"), RaceID)));
		return;
	}
	const FName IdCheckpoints(*FString::Printf(TEXT("SpawnCheckpoints_%lld"), RaceID));
	LoadingSubsystem->SetRunning(IdCheckpoints);
	LoadingSubsystem->SetRunning(IdPath);
	
	if (Georeference)
	{
		RacePath = RacePathDatas;
		RaceId = RaceID;
		
		if (!SettingsSubsystem->DoesSettingsExist(RaceID))
		{
			FSettings NewSettings = FSettings(
				RaceID,
				TEXT("https://simulacre.ltvprod.cc/"),
				1.0f,
				0.f,
				1.f,
				10.f,
				0,
				FMinMax(FVector(30.0f), FVector(200.f)),
				-25.f,
				50000.f,
				-500.f);	
				NewSettings.bGeoidCorrected = true; // nouvelle course : ZOffset deja relatif au trace corrige
				SettingsSubsystem->CreateTrailSettingsById(RaceID, NewSettings);
		}

		// L'altitude GPS est au-dessus du niveau de la mer, Cesium attend une hauteur ellipsoidale :
		// on ajoute l'ecart du geoide a chaque point (~50 m dans les Alpes). Les ZOffset regles avant
		// cette correction sont ajustes une fois pour que le trace ne bouge pas.
		const bool bGeoid = FGeoidGrid::IsAvailable();
		ZOffset = bGeoid
			? SettingsSubsystem->ApplyGeoidCorrectionById(RaceID, FGeoidGrid::UndulationM(RacePath.Points[0].lon, RacePath.Points[0].lat) * 100.f)
			: SettingsSubsystem->GetZOffsetById(RaceID);
				
		if (ShiftComp)
			ShiftComp->SetActive(false);
		
		Root->SetMobility(EComponentMobility::Movable);
		Georeference->SetOriginLongitudeLatitudeHeight(
			FVector(RacePath.Points[0].lon, RacePath.Points[0].lat, RacePath.Points[0].ele));
		OnGeoRefLocation.Broadcast(RaceID, 
			FVector(RacePath.Points[0].lon, RacePath.Points[0].lat, RacePath.Points[0].ele));
		
		FVector PathLocation = Georeference->TransformLongitudeLatitudeHeightPositionToUnreal(
			FVector(RacePath.Points[0].lon, RacePath.Points[0].lat,
				RacePath.Points[0].ele + (bGeoid ? FGeoidGrid::UndulationM(RacePath.Points[0].lon, RacePath.Points[0].lat) : 0.0)));
		PathLocation.Z += ZOffset;
		SetActorLocation(PathLocation, false);

		SplinePath->ClearSplinePoints(false);
		SlopePath->ClearSplinePoints(false);
		TravelPath->ClearSplinePoints(false);
		int32 cpt = 0;
		const int32 Total = RacePath.Points.Num();
		for (FRacePathPoint Point  : RacePath.Points)
		{
			const double HeightM = Point.ele + (bGeoid ? FGeoidGrid::UndulationM(Point.lon, Point.lat) : 0.0);
			FVector UE = Georeference->TransformLongitudeLatitudeHeightPositionToUnreal(FVector(Point.lon, Point.lat, HeightM));
			UE.Z += ZOffset;
			SplinePath->AddSplinePoint(UE, ESplineCoordinateSpace::World, false);
			SlopePath->AddSplinePoint(UE, ESplineCoordinateSpace::World, false);
			if (FMath::Modulo(cpt, 25) == 0 || cpt == Total -1)
			{
				const float P = float(cpt + 1) / float(Total);
				LoadingSubsystem->Update(IdPath, P,
					FText::FromString(FString::Printf(TEXT("%d/%d"), cpt, Total)));
			}	
			
			// Checkpoints
			LoadingSubsystem->SetRunning(IdCheckpoints);
			int32 ChkIndex = 0;
			if (!RacePathDatas.Points[cpt].datas.name.IsEmpty())
			{
				if (!GetWorld()) return;
				LockedPoints.Add(UE);
				if (SpawnCheckpointAt(RaceID, RacePathDatas.Points[cpt].datas, UE))
				{
					LoadingSubsystem->Update(IdCheckpoints, 1.f, FText::FromString(FString::Printf(TEXT("Checkpoint %s spawned"), *RacePathDatas.Points[cpt].datas.name)));
				}
				ChkIndex++;
			}
			cpt++;
		} 
		LoadingSubsystem->Complete(IdCheckpoints, FText::FromString(FString::Printf(TEXT("Checkpoints spawned for race %lld"), RaceID)));
	}
	
	SplinePath->UpdateSpline();
	SlopePath->UpdateSpline();
	
	PathFly::BuildRail(SplinePath, TravelPath, ToleranceMeters, LockedPoints, SampleStepMeters);
	FollowRail(SpringArmComponent, CameraComponent, TravelPath, DistanceCm, bForward ? 1.f : -1.f, 0.f);
	BuildKms(RaceID);
		
	LoadingSubsystem->Complete(IdKm, FText::FromString(FString::Printf(TEXT("Kms %lld built"), RaceID)));
	RebuildPathSplineMeshes(RaceID);
	RebuildSlopeSplineMeshes(RaceID);

	// Altitude GPS imprecise (5 a 30 m) : on cale le trace sur le sol reel des tuiles Cesium
	DrapeOnTerrain();
}

/**
 * @brief Création du tracé
 * @note Méthode interne
 */
void APath::RebuildPathSplineMeshes(int64 RaceID)
{	
	RaceSubsystem = FWorldUtils::GetGISubsystemOrLog<URaceSubsystem>(this, TEXT(__FUNCTION__), true);
	const FRaceSetup& CurrentSetup = RaceSubsystem->GetRaceSetupById(RaceID);
	FLinearColor LinearColor = FLinearColor::FromSRGBColor(FColor::FromHex(CurrentSetup.color));
	
	Root->SetMobility(EComponentMobility::Static);
	const float TotalLen = SplinePath->GetSplineLength();
	for (int32 i=0; i< SplinePath->GetNumberOfSplinePoints()-1;++i)
	{
		const float StartDist = SplinePath->GetDistanceAlongSplineAtSplinePoint(i);
		const float EndDist   = SplinePath->GetDistanceAlongSplineAtSplinePoint(i + 1);
		
		USplineMeshComponent* SMC = NewObject<USplineMeshComponent>(this);
		PathSplineMeshes.Add(SMC);
		SMC->CreationMethod = EComponentCreationMethod::Instance;
		this->AddInstanceComponent(SMC);

		SMC->SetComponentTickEnabled(false);
		SMC->SetGenerateOverlapEvents(false);
		SMC->SetMobility(EComponentMobility::Movable);
		SMC->SetStaticMesh(SplineStaticMesh);

		SMC->SetupAttachment(SlopePath);
		SMC->SetTranslucentSortPriority(-20); // trace dessine avant les poteaux (-10) et les panneaux
		SMC->RegisterComponent();
			
		SMC->SetForwardAxis(ESplineMeshAxis::Z);
		SMC->SetStartScale(FVector2D(50.f, 50.f));
		SMC->SetEndScale(FVector2D(50.f, 50.f));
		
		FRacePathPoint Point1 = RacePath.Points[i];
		FRacePathPoint Point2 = RacePath.Points[i+1];
		FVector Point1Location = SplinePath->GetLocationAtSplinePoint(i, ESplineCoordinateSpace::Local);
		FVector Point2Location = SplinePath->GetLocationAtSplinePoint(i+1, ESplineCoordinateSpace::Local);
		FVector Point1Tangent = SplinePath->GetTangentAtSplinePoint(i, ESplineCoordinateSpace::Local);
		FVector Point2Tangent = SplinePath->GetTangentAtSplinePoint(i+1, ESplineCoordinateSpace::Local);
		SMC->SetStartAndEnd(Point1Location, Point1Tangent, Point2Location, Point2Tangent);
		
		// StartNorm
		SMC->SetCustomPrimitiveDataFloat(0, StartDist / TotalLen);
		//LenNorm
		SMC->SetCustomPrimitiveDataFloat(1, (EndDist - StartDist) / TotalLen);
		
		// Start / End en local space du composant
		SMC->SetCustomPrimitiveDataVector3(2, Point1Location);	// M_Glow
		SMC->SetCustomPrimitiveDataVector3(6, Point2Location);
		SMC->SetCustomPrimitiveDataFloat(10, 0.f); // Slope value
		SMC->SetCustomPrimitiveDataFloat(11, 0.f); // UseSlope = 0	M_MasterPC
		SMC->SetCustomPrimitiveDataVector4(12, LinearColor); // Color (12->15)
		SMC->SetCustomPrimitiveDataFloat(16, SettingsSubsystem->GetGlowById(RaceID) * PathGlow::Gain(GetWorld(), false));
		// M_GlowFilament : abscisse de debut et longueur du troncon en metres (brins continus d'un troncon a l'autre)
		SMC->SetCustomPrimitiveDataFloat(17, StartDist * 0.01f);
		SMC->SetCustomPrimitiveDataFloat(18, (EndDist - StartDist) * 0.01f);
		SMC->SetHiddenInGame(true);
	}
	Root->SetMobility(EComponentMobility::Movable);
}

/**
 * @brief Création de la slope
 * @note Méthode interne
 */
void APath::RebuildSlopeSplineMeshes(int64 RaceID)
{
	constexpr float SegmentLenM = 150.f;
	TArray<FPointIndexSegment> OutSegments;
	
	OutSegments.Reset();
	const int32 NumPts = SlopePath->GetNumberOfSplinePoints();
	if (NumPts < 2) return;

	FPointIndexSegment CurrentSegment;
	CurrentSegment.StartIndex = 0;
	CurrentSegment.StartDistanceCm = SlopePath->GetDistanceAlongSplineAtSplinePoint(0);
	CurrentSegment.Indices.Add(0);

	for (int32 i = 1; i < NumPts; ++i)
	{
		CurrentSegment.Indices.Add(i);

		const float Di = SlopePath->GetDistanceAlongSplineAtSplinePoint(i);
		const float Delta = Di - CurrentSegment.StartDistanceCm;

		if (Delta >= SegmentLenM && CurrentSegment.Indices.Num() >= 2)
		{
			CurrentSegment.EndIndex = i;
			CurrentSegment.EndDistanceCm = Di;
			OutSegments.Add(CurrentSegment);

			CurrentSegment = FPointIndexSegment{};
			CurrentSegment.StartIndex = i;
			CurrentSegment.StartDistanceCm = Di;
			CurrentSegment.Indices.Add(i);
		}
	}

	if (CurrentSegment.Indices.Num() >= 2)
	{
		const int32 LastIdx = CurrentSegment.Indices.Last();
		CurrentSegment.EndIndex = LastIdx;
		CurrentSegment.EndDistanceCm = SlopePath->GetDistanceAlongSplineAtSplinePoint(LastIdx);
		OutSegments.Add(CurrentSegment);
	}
	const float TotalLen = SlopePath->GetSplineLength();

	// Pente en % (metres de denivele pour 100 m) de chaque troncon entre deux points GPS, et valeur
	// a chaque jonction = moyenne des deux troncons qui s'y touchent. Le materiau garde la couleur
	// du troncon en son centre et fond vers la valeur de jonction pres de ses extremites : deux
	// troncons voisins ont donc la meme couleur a leur jonction, sans coupe nette.
	// CPD 10 = pente du troncon, CPD 12 = jonction de debut, CPD 13 = jonction de fin.
	TArray<float> DistM;
	DistM.SetNumUninitialized(NumPts);
	for (int32 i = 0; i < NumPts; ++i)
	{
		DistM[i] = SlopePath->GetDistanceAlongSplineAtSplinePoint(i) / 100.f;
	}
	// Pente absolue (la couleur ne depend que de la valeur absolue) mesuree sur au moins
	// SlopeWindowM autour du milieu du troncon : l'altitude GPS est bruitee (pentes brutes qui
	// alternent -15 % / +12 % d'un point a l'autre), et moyenner des pentes de signes opposes a
	// une jonction donnait une valeur proche de 0, donc des coupes claires.
	constexpr float SlopeWindowM = 250.f;
	TArray<float> SegGrade; // SegGrade[i] = pente absolue du troncon [i, i+1]
	SegGrade.SetNumZeroed(NumPts - 1);
	for (int32 i = 0; i < NumPts - 1; ++i)
	{
		const float Mid = 0.5f * (DistM[i] + DistM[i + 1]);
		int32 J0 = i, J1 = i + 1;
		while (J0 > 0 && Mid - DistM[J0] < 0.5f * SlopeWindowM) --J0;
		while (J1 < NumPts - 1 && DistM[J1] - Mid < 0.5f * SlopeWindowM) ++J1;
		const float Run = DistM[J1] - DistM[J0];
		SegGrade[i] = Run > 1.f ? FMath::Abs(RacePath.Points[J1].ele - RacePath.Points[J0].ele) / Run * 100.f : 0.f;
	}
	// Lissage supplementaire entre troncons voisins : evite les petits morceaux de couleur isoles
	constexpr int32 SlopeSmoothPasses = 4;
	for (int32 Pass = 0; Pass < SlopeSmoothPasses && SegGrade.Num() > 2; ++Pass)
	{
		TArray<float> Prev = SegGrade;
		for (int32 i = 1; i < SegGrade.Num() - 1; ++i)
		{
			SegGrade[i] = 0.25f * Prev[i - 1] + 0.5f * Prev[i] + 0.25f * Prev[i + 1];
		}
	}
	TArray<float> Junction; // Junction[i] = valeur au point i
	Junction.SetNumZeroed(NumPts);
	for (int32 i = 0; i < NumPts; ++i)
	{
		const float Before = i > 0 ? SegGrade[i - 1] : SegGrade[0];
		const float After = i < NumPts - 1 ? SegGrade[i] : SegGrade[NumPts - 2];
		Junction[i] = 0.5f * (Before + After);
	}

	Root->SetMobility(EComponentMobility::Static);
	for (const FPointIndexSegment& Seg : OutSegments)
	{
		const int32 I0 = Seg.Indices[0];
		const int32 I1 = Seg.Indices.Last();
		
		for (int32 k = 0; k < Seg.Indices.Num() - 1; ++k)
		{
			USplineMeshComponent* SMC = NewObject<USplineMeshComponent>(this);
			SlopeSplineMeshes.Add(SMC);
			SMC->CreationMethod = EComponentCreationMethod::Instance;
			this->AddInstanceComponent(SMC);

			SMC->SetComponentTickEnabled(false);
			SMC->SetGenerateOverlapEvents(false);
			SMC->SetMobility(EComponentMobility::Movable);
			SMC->SetStaticMesh(SplineStaticMesh);

			SMC->SetupAttachment(SlopePath);
			SMC->SetTranslucentSortPriority(-20); // trace dessine avant les poteaux (-10) et les panneaux
			SMC->RegisterComponent();
			
			SMC->SetForwardAxis(ESplineMeshAxis::Z);
			SMC->SetStartScale(FVector2D(50.f, 50.f));
			SMC->SetEndScale(FVector2D(50.f, 50.f));
			
			const int32 A = Seg.Indices[k];
			const int32 B = Seg.Indices[k + 1];
			const FVector StartPos = SlopePath->GetLocationAtSplinePoint(A, ESplineCoordinateSpace::Local);
			const FVector EndPos   = SlopePath->GetLocationAtSplinePoint(B, ESplineCoordinateSpace::Local);
			const FVector StartTan = SlopePath->GetTangentAtSplinePoint(A, ESplineCoordinateSpace::Local);
			const FVector EndTan   = SlopePath->GetTangentAtSplinePoint(B, ESplineCoordinateSpace::Local);
			SMC->SetStartAndEnd(StartPos, StartTan, EndPos, EndTan);
			
			const float StartDist = SplinePath->GetDistanceAlongSplineAtSplinePoint(I0);
			const float EndDist   = SplinePath->GetDistanceAlongSplineAtSplinePoint(I1);
			
			// StartNorm
			SMC->SetCustomPrimitiveDataFloat(0, StartDist / TotalLen);
			//LenNorm
			SMC->SetCustomPrimitiveDataFloat(1, (EndDist - StartDist) / TotalLen);
		
			// Start / End en local space du composant
			SMC->SetCustomPrimitiveDataVector3(2, StartPos);	// M_Glow
			SMC->SetCustomPrimitiveDataVector3(6, EndPos);
			
			SMC->SetCustomPrimitiveDataFloat(10, SegGrade[A]);	// SlopeMeters (signé) : pente % du troncon
			SMC->SetCustomPrimitiveDataFloat(12, Junction[A]);	// valeur a la jonction de debut
			SMC->SetCustomPrimitiveDataFloat(13, Junction[B]);	// valeur a la jonction de fin
			SMC->SetCustomPrimitiveDataFloat(11, 1.f);	// UseSlope = 1
			SMC->SetCustomPrimitiveDataFloat(16, SettingsSubsystem->GetGlowById(RaceID) * PathGlow::Gain(GetWorld(), false));
			// M_GlowFilament : abscisse de debut et longueur de CE troncon en metres (0/1 ci-dessus couvrent tout le segment de pente)
			const float DistA = SplinePath->GetDistanceAlongSplineAtSplinePoint(A);
			const float DistB = SplinePath->GetDistanceAlongSplineAtSplinePoint(B);
			SMC->SetCustomPrimitiveDataFloat(17, DistA * 0.01f);
			SMC->SetCustomPrimitiveDataFloat(18, (DistB - DistA) * 0.01f);
			SMC->SetHiddenInGame(true);
		}
	}
	Root->SetMobility(EComponentMobility::Movable);
	OnPathEndDrawing.Broadcast(RaceID);
	
	const FName IdPath(*FString::Printf(TEXT("SpawnPath_%lld"), RaceId));
	LoadingSubsystem->Complete(IdPath, FText::FromString(FString::Printf(TEXT("Path %lld built"), RaceID)));
	const FName IdCheckpoints(*FString::Printf(TEXT("SpawnCheckpoints_%lld"), RaceID));
	LoadingSubsystem->Complete(IdCheckpoints);
}

TSubclassOf<AActor> APath::GetKmClassForRace(const FRaceSetup& RaceSetup) const
{
	const FString Base = UTemplateSubsystem::GetForRace(this, RaceSetup).Base;
	if (Base == TEXT("UTMB"))
	{
		return AKm_UTMB::StaticClass();
	}
	if (Base == TEXT("GTWS"))
	{
		return AKm_GTWS::StaticClass();
	}
	if (Base == TEXT("Nike"))
	{
		return AKm_Nike::StaticClass();
	}
	return AKm_Generic::StaticClass();
}

/**
 * @brief Création des bornes kilométriques
 * @return Méthode interne
 */
bool APath::BuildKms(int64 RaceID)
{
	const FName IdKm(*FString::Printf(TEXT("BuildKms_%lld"), RaceID));
	LoadingSubsystem->SetRunning(IdKm, FText::FromString(FString::Printf(TEXT("Kms %lld construction"), RaceID)));
	
	float MaxDist = SplinePath->GetSplineLength();
	for (float dist = 100000.f; dist <= MaxDist; dist+=100000.f)
	{
		FVector KmLocation = SplinePath->GetLocationAtDistanceAlongSpline(dist, ESplineCoordinateSpace::World);
		if (UWorld* World = GetWorld())
		{
			const FRotator Rotation = FRotator(0.0f, 0.0f, 0.0f);
			const FVector Scale = FVector(5.f);
			const FTransform SpawnTransform = FTransform(Rotation, KmLocation, Scale);
			const FRaceSetup& RaceSetup = RaceSubsystem->GetRaceSetupById(RaceID);
			TObjectPtr<AActor> SpawnedActor = nullptr;
			const TSubclassOf<AActor> KmClass = GetKmClassForRace(RaceSetup);
			SpawnedActor = PathSubsystem->SpawnKmActor(World, KmClass, SpawnTransform);
			
			if(TObjectPtr<AKm> Km = Cast<AKm>(SpawnedActor))
			{
				KmsArray.AddUnique(Km);
			}
			if (IKmInterface* KmInterface = Cast<IKmInterface>(SpawnedActor)){
			
				KmInterface->UpdateKm(RaceID, FText::FromString(FString::Printf(TEXT("%.0f Km"), SplinePath->GetDistanceAlongSplineAtLocation(KmLocation, ESplineCoordinateSpace::World)/100000.f)));
				SpawnedActor->SetActorHiddenInGame(true);
				SpawnedActor->AttachToActor(this, FAttachmentTransformRules::KeepWorldTransform);
			}
		}
	}
	Kms.Add(RaceID, KmsArray);
	return true;
}

/**
 * @brief Travelling
 */
void APath::StartTravelForward()
{
	if (APlayerController* PC = UGameplayStatics::GetPlayerController(GetWorld(), 0))
	{
		if (!OriginalViewTarget)
		{
			OriginalViewTarget = PC->GetViewTarget();
		}
		BroadCastSubsystem->RequestViewTarget(PC, this, 1.f);
	}
	bForward = true;
	if (DistanceCm <= 0.f)
	{
		// Depart (pas une reprise apres pause) : rail reconstruit avec le lissage courant de la regie
		PathFly::BuildRail(SplinePath, TravelPath, ToleranceMeters, LockedPoints, SampleStepMeters);
		FollowRail(SpringArmComponent, CameraComponent, TravelPath, DistanceCm, 1.f, 0.f);
	}
	PathFly::SetPawnInput(GetWorld(), false);
	SetActorTickEnabled(true);
}
void APath::StartTravelBackward()
{
	if (APlayerController* PC = UGameplayStatics::GetPlayerController(GetWorld(), 0))
	{
		if (!OriginalViewTarget)
		{
			OriginalViewTarget = PC->GetViewTarget();
		}
		BroadCastSubsystem->RequestViewTarget(PC, this, 1.f);
	}
	bForward = false;
	PathFly::BuildRail(SplinePath, TravelPath, ToleranceMeters, LockedPoints, SampleStepMeters);
	DistanceCm = TravelPath->GetSplineLength();
	FollowRail(SpringArmComponent, CameraComponent, TravelPath, DistanceCm, -1.f, 0.f);
	PathFly::SetPawnInput(GetWorld(), false);
	SetActorTickEnabled(true);
}
void APath::StopTravel()
{
	if (APlayerController* PC = UGameplayStatics::GetPlayerController(GetWorld(), 0))
	{
		if (OriginalViewTarget)
		{
			BroadCastSubsystem->RequestViewTarget(PC, OriginalViewTarget, 1.f);
			OriginalViewTarget = nullptr;
		}
	}
	DistanceCm = 0.f;
	PathFly::ResetPad();
	PathFly::SetPawnInput(GetWorld(), true);
	FollowRail(SpringArmComponent, CameraComponent, TravelPath, DistanceCm, 1.f, 0.f);
	SetActorTickEnabled(false);
}

/**
 * @brief Pulse
 */
void APath::StartPulse() const
{
	UWorld* World = GetWorld();
	if (!World) return;

	UMaterialParameterCollection* MPC = PulseMPC.LoadSynchronous();
	if (PulseMPC)
	{
		if (UMaterialParameterCollectionInstance* Inst = GetWorld()->GetParameterCollectionInstance(MPC))
		{
			Inst->SetScalarParameterValue(TEXT("PulseEnabled"), 1.0f);
		}
	}
}
void APath::StopPulse() const
{
	UWorld* World = GetWorld();
	if (!World) return;

	UMaterialParameterCollection* MPC = PulseMPC.LoadSynchronous();
	if (PulseMPC)
	{
		if (UMaterialParameterCollectionInstance* Inst = GetWorld()->GetParameterCollectionInstance(MPC))
		{
			Inst->SetScalarParameterValue(TEXT("PulseEnabled"), 0.0f);
		}
	}
}
void APath::UpdatePulseSpeed(float NewSpeed) const
{
	UWorld* World = GetWorld();
	if (!World) return;

	UMaterialParameterCollection* MPC = PulseMPC.LoadSynchronous();
	if (PulseMPC)
	{
		if (UMaterialParameterCollectionInstance* Inst = GetWorld()->GetParameterCollectionInstance(MPC))
		{
			Inst->SetScalarParameterValue(TEXT("PulseSpeed"), NewSpeed);
		}
	}
}
void APath::UpdatePulseGlow(float NewPulseGlow) const
{
	
	UWorld* World = GetWorld();
	if (!World) return;

	UMaterialParameterCollection* MPC = PulseMPC.LoadSynchronous();
	if (PulseMPC)
	{
		if (UMaterialParameterCollectionInstance* Inst = GetWorld()->GetParameterCollectionInstance(MPC))
		{
			PathGlow::PulseBase = NewPulseGlow;
			Inst->SetScalarParameterValue(TEXT("PulseIntensity"), NewPulseGlow * PathGlow::Gain(World, true));
		}
	}
	
}

/**
 * @brief Toggle displays
 * @param bShowPath 
 */
namespace PathDrape { extern TSet<TWeakObjectPtr<APath>> PendingApply; }

void APath::ChangePathVisibility(bool bShowPath)
{
	bPathShown = bShowPath;
	// Hauteurs du drape arrivees pendant que le trace etait cache : appliquees une fois, maintenant
	if (bShowPath && PathDrape::PendingApply.Contains(this)) ApplyDrape();
	if (PathSplineMeshes.Num() > 0)
	{
		for (TObjectPtr<USplineMeshComponent> SplineMeshComponent : PathSplineMeshes)
		{
			SplineMeshComponent->SetHiddenInGame(!bShowPath);
		}
	} else
	{
		UE_LOG(LogTemp, Error, TEXT("No path components have been set"));
	}
	// Les segments visibles (onglet Segments de la regie) restent affiches
	if (UPathSegmentsComponent* SegmentsComp = FindComponentByClass<UPathSegmentsComponent>())
	{
		SegmentsComp->OnPathVisibilityChanged(bShowPath);
	}
}
void APath::ChangeSlopeVisibility(bool bShowPath)
{
	if (PathSplineMeshes.Num() > 0)
	{
		for (TObjectPtr<USplineMeshComponent> SplineMeshComponent : SlopeSplineMeshes)
		{
			SplineMeshComponent->SetHiddenInGame(!bShowPath);
		}
	}
	else
	{
		UE_LOG(LogTemp, Error, TEXT("No slope components have been set"));
	}
}
void APath::ChangeKmsVisibility(bool bShowKm)
{
	// Find plutot que [] : bornes pas encore construites (trace en cours de dessin) = rien a faire, pas d'assert
	const TArray<TObjectPtr<AKm>>* RaceKms = Kms.Find(RaceId);
	if (!RaceKms) return;
	for (const TObjectPtr<AKm>& km : *RaceKms)
	{
		if (IsValid(km)) km->SetActorHiddenInGame(!bShowKm);
	}
}

/**
 * @brief Updating Glow value
 * @param NewGlow 
 * @param RaceID 
 */
void APath::UpdatePathGlow(float NewGlow, int64 RaceID)
{
	const float Dosed = NewGlow * PathGlow::Gain(GetWorld(), false);
	for (TObjectPtr<USplineMeshComponent> SplineMeshComponent : PathSplineMeshes)
	{
		SplineMeshComponent->SetCustomPrimitiveDataFloat(16, Dosed);
	}
	for (TObjectPtr<USplineMeshComponent> SplineMeshComponent : SlopeSplineMeshes)
	{
		SplineMeshComponent->SetCustomPrimitiveDataFloat(16, Dosed);
	}
	SettingsSubsystem->SetGlowById(NewGlow, RaceID);
}

void APath::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);

	if (!TravelPath) return;

	// Vitesse regie (ts.Fly.SpeedMps, remplace SpeedMetersPerSec), crans du pad, ralenti dans les demi-tours
	PathFly::ReadPad(GetWorld(), DeltaTime);
	const float TightSpeed = FMath::Lerp(1.f, FMath::Clamp(PathFly::CVarTightSlow.GetValueOnGameThread(), 0.1f, 1.f), PathFly::State.Tight);
	const float SpeedCmPerSec = FMath::Max(0.f, PathFly::CVarSpeed.GetValueOnGameThread()) * PathFly::State.SpeedMult * TightSpeed * 100.f;

	if (bForward)
	{
		DistanceCm += SpeedCmPerSec * DeltaTime;

		const float MaxCm = TravelPath->GetSplineLength();
		DistanceCm = FMath::Clamp(DistanceCm, 0.f, MaxCm);
	} else
	{
		DistanceCm -= SpeedCmPerSec * DeltaTime;
		const float MaxCm = TravelPath->GetSplineLength();
		DistanceCm = FMath::Clamp(DistanceCm, 0.f, MaxCm);
	}

	const float Tight = FollowRail(SpringArmComponent, CameraComponent, TravelPath, DistanceCm, bForward ? 1.f : -1.f, DeltaTime);
	PathFly::State.Tight = FMath::Lerp(PathFly::State.Tight, Tight, PathFly::Alpha(DeltaTime, 1.f));
}

// HELPERS
FVector APath::GetClosestSplineLocation(FVector RunnerLocation) const
{
	return SplinePath->GetLocationAtSplineInputKey(SplinePath->FindInputKeyClosestToWorldLocation(RunnerLocation), ESplineCoordinateSpace::World);
	
}
FVector APath::GetLocationAtDistance(float Distance) const
{
	return SplinePath->GetWorldLocationAtDistanceAlongSpline(Distance);
}

float APath::GetDistanceAlongSpline(FVector RunnerLocation) const
{
	return SplinePath->GetDistanceAlongSplineAtLocation(RunnerLocation, ESplineCoordinateSpace::World);
}

void APath::SetRacePath(const FRacePath& NewRacePath)
{
	RacePath = NewRacePath;
}
void APath::HandleCheckpointsDatasGathered(int64 RaceID, FCheckpoints CheckpointsDatas)
{
	NbCheckpoints = CheckpointsDatas.Checkpoints.Num(); 
}

AActor* APath::SpawnCheckpointAt(int64 RaceID, const FRaceCheckpoint& Datas, const FVector& Location)
{
	UWorld* World = GetWorld();
	if (!World) return nullptr;

	const FTransform SpawnTransform = FTransform(FRotator(0.0f, 0.0f, 0.0f), Location, FVector(40.0f));
	const FRaceSetup& RaceSetup = RaceSubsystem->GetRaceSetupById(RaceID);
	const TSubclassOf<AActor> CheckpointClass = GetCheckpointClassForRace(RaceSetup);
	AActor* SpawnedActor = CheckpointSubsystem->SpawnCheckpointActor(RaceID, Datas.checkpointId, World, CheckpointClass, SpawnTransform);

	ICheckpointInterface* CheckpointInterface = Cast<ICheckpointInterface>(SpawnedActor);
	if (!CheckpointInterface) return nullptr;
	CheckpointInterface->UpdateCheckpoint(Datas, RaceSetup);
	SpawnedActor->SetActorHiddenInGame(true);
	SpawnedActor->AttachToActor(this, FAttachmentTransformRules::KeepWorldTransform);
	return SpawnedActor;
}

/** Remplace la valeur d'un parametre (lat=..., lon=...) dans l'URL meteo d'un checkpoint */
static FString ReplaceUrlParam(const FString& Url, const FString& Key, const FString& Value)
{
	const FString Needle = Key + TEXT("=");
	int32 Start = Url.Find(Needle);
	if (Value.IsEmpty() || Start == INDEX_NONE) return Url;
	Start += Needle.Len();
	int32 End = Url.Find(TEXT("&"), ESearchCase::CaseSensitive, ESearchDir::FromStart, Start);
	if (End == INDEX_NONE) End = Url.Len();
	return Url.Left(Start) + Value + Url.Mid(End);
}

bool APath::MoveCheckpoint(int64 CheckpointID, int32 PathIndex, float Distance, float Elevation, float Altitude, const FString& Lat, const FString& Lon)
{
	if (!SplinePath || !CheckpointSubsystem || !RacePath.Points.IsValidIndex(PathIndex) || PathIndex >= SplinePath->GetNumberOfSplinePoints())
	{
		return false;
	}
	const int32 OldIndex = RacePath.Points.IndexOfByPredicate([CheckpointID](const FRacePathPoint& Point)
	{
		return !Point.datas.name.IsEmpty() && Point.datas.checkpointId == CheckpointID;
	});
	if (OldIndex == PathIndex) return true;
	if (!RacePath.Points[PathIndex].datas.name.IsEmpty()) return false; // point deja pris par un autre checkpoint

	// Checkpoint jamais rattache au trace : ses donnees viennent de la liste des checkpoints
	FRaceCheckpoint Datas;
	if (OldIndex != INDEX_NONE)
	{
		Datas = RacePath.Points[OldIndex].datas;
	}
	else if (const FCheckpoints* Chks = CheckpointSubsystem->GetCheckpointsByRaceId(RaceId))
	{
		if (const FRaceCheckpoint* Found = Chks->Checkpoints.FindByPredicate([CheckpointID](const FRaceCheckpoint& Chk) { return Chk.checkpointId == CheckpointID; }))
		{
			Datas = *Found;
		}
	}
	if (Datas.name.IsEmpty()) return false;

	Datas.distance = Distance;
	Datas.elevation = Elevation;
	Datas.altitude = Altitude;
	Datas.weather = ReplaceUrlParam(ReplaceUrlParam(Datas.weather, TEXT("lat"), Lat), TEXT("lon"), Lon);

	const FVector NewLocation = SplinePath->GetLocationAtSplinePoint(PathIndex, ESplineCoordinateSpace::World);
	AActor* CheckpointActor = nullptr;
	if (OldIndex != INDEX_NONE)
	{
		CheckpointActor = CheckpointSubsystem->GetCheckpointActor(RaceId, CheckpointID);
		if (!CheckpointActor) return false;
		CheckpointActor->SetActorLocation(NewLocation);

		// Le rail du travelling passe par les checkpoints : il prend le nouveau point a son prochain depart
		const FVector OldLocation = SplinePath->GetLocationAtSplinePoint(OldIndex, ESplineCoordinateSpace::World);
		int32 Locked = INDEX_NONE;
		double BestDistSq = TNumericLimits<double>::Max();
		for (int32 i = 0; i < LockedPoints.Num(); ++i)
		{
			const double DistSq = FVector::DistSquared(LockedPoints[i], OldLocation);
			if (DistSq < BestDistSq)
			{
				BestDistSq = DistSq;
				Locked = i;
			}
		}
		if (Locked != INDEX_NONE) LockedPoints[Locked] = NewLocation;
		else LockedPoints.Add(NewLocation);
		RacePath.Points[OldIndex].datas = FRaceCheckpoint();
	}
	else
	{
		CheckpointActor = SpawnCheckpointAt(RaceId, Datas, NewLocation);
		if (!CheckpointActor) return false;
		LockedPoints.Add(NewLocation);
	}
	RacePath.Points[PathIndex].datas = Datas;

	if (ACheckpoint* Checkpoint = Cast<ACheckpoint>(CheckpointActor))
	{
		Checkpoint->RefreshCheckpointValues(Datas);
	}
	// Segments du trace dont une borne est posee sur ce checkpoint : ils le suivent
	if (UPathSegmentsComponent* SegmentsComp = FindComponentByClass<UPathSegmentsComponent>())
	{
		SegmentsComp->Refresh();
	}
	CheckpointSubsystem->UpdateCheckpointDatas(RaceId, Datas);
	return true;
}

void APath::SetBroadcastCaptureEnabled_Implementation(bool bEnabled, class UTextureRenderTarget2D* SharedRT)
{
	if (bEnabled)
	{
		OwlCapture->SetComponentTickEnabled(true);
		OwlCapture->Activate(true);
		OwlCapture->bPauseRendering = false;
		OwlCapture->TextureTarget = SharedRT;
	} else
	{
		OwlCapture->bPauseRendering = true;            // pause
		OwlCapture->SetComponentTickEnabled(false);    // stop tick
		OwlCapture->Deactivate();

		OwlCapture->TextureTarget = nullptr;
	}
}

// -------------------- Drape du trace sur les tuiles Cesium
namespace PathDrape
{
	static TAutoConsoleVariable<int32> CVarEnabled(TEXT("ts.Path.Drape"), 1, TEXT("Cale le trace sur les tuiles Cesium (0 = altitude GPS brute)"));
	static TAutoConsoleVariable<int32> CVarSnap(TEXT("ts.Path.DrapeSnap"), 1, TEXT("Drape du trace : 1 = pose le trace a sol + marge partout (monte et descend), 0 = ne fait que monter les points sous le sol"));
	static TAutoConsoleVariable<float> CVarClearance(TEXT("ts.Path.DrapeClearanceM"), 1.5f, TEXT("Drape du trace : hauteur au-dessus du sol Cesium (m)"));
	static TAutoConsoleVariable<float> CVarStep(TEXT("ts.Path.DrapeStepM"), 10.f, TEXT("Drape du trace : pas d'echantillonnage du sol entre deux points GPS (m)"));
	static TAutoConsoleVariable<float> CVarRamp(TEXT("ts.Path.DrapeRampPct"), 15.f, TEXT("Drape du trace : pente max (%) des rampes autour d'un point remonte par une corde, pour que le tube ne fasse pas de vagues"));
	static TAutoConsoleVariable<float> CVarMaxShift(TEXT("ts.Path.DrapeMaxShiftM"), 80.f, TEXT("Drape du trace : ecart max (m) entre altitude GPS et sol au-dela duquel l'echantillon est ignore (aberrant)"));
	static TAutoConsoleVariable<int32> CVarChunk(TEXT("ts.Path.DrapeChunk"), 800, TEXT("Drape du trace : hauteurs demandees a Cesium par paquet ; chaque paquet est applique et mis en cache des son arrivee"));

	static FAutoConsoleCommandWithWorld CmdRedrape(TEXT("ts.Path.Redrape"),
		TEXT("Redemande a Cesium la hauteur du sol sous tous les traces (ignore le cache) et les recale"),
		FConsoleCommandWithWorldDelegate::CreateLambda([](UWorld* World)
		{
			for (TActorIterator<APath> It(World); It; ++It) It->DrapeOnTerrain(true);
		}));
	static FAutoConsoleCommandWithWorld CmdReapply(TEXT("ts.Path.DrapeApply"),
		TEXT("Reapplique le drape deja mesure (apres un changement de ts.Path.DrapeClearanceM, DrapeSnap ou DrapeRampPct)"),
		FConsoleCommandWithWorldDelegate::CreateLambda([](UWorld* World)
		{
			for (TActorIterator<APath> It(World); It; ++It) It->ApplyDrape();
		}));

	/** Hauteur du sol d'une requete que Cesium n'a pas (encore) servie */
	static constexpr double NoGround = -1.0e9;
	/** Requete servie par Cesium sans sol (mer, trou de tuiles) : mise en cache pour ne pas la redemander a chaque lancement */
	static constexpr double NoSample = -2.0e9;

	/** Traces caches dont le drape a recu des hauteurs : applique a l'affichage plutot qu'a chaque paquet (~15 ms de game thread) */
	TSet<TWeakObjectPtr<APath>> PendingApply;

	/** Tileset du sol : Google Photorealistic si on le reconnait, sinon le premier visible */
	static ACesium3DTileset* FindGroundTileset(UWorld* World)
	{
		ACesium3DTileset* Fallback = nullptr;
		for (TActorIterator<ACesium3DTileset> It(World); It; ++It)
		{
			// Relief du style Carto : pas le sol de reference (le cache de drape garde les hauteurs Google)
			if (It->IsHidden() || It->ActorHasTag(TEXT("LTV_StyleTerrain"))) continue;
			if (It->GetActorNameOrLabel().Contains(TEXT("Google"))) return *It;
			if (!Fallback) Fallback = *It;
		}
		return Fallback;
	}

	static void SaveCache(const FString& Path, TArray<double>& Ground)
	{
		TArray<uint8> Bytes;
		FMemoryWriter Writer(Bytes);
		Writer << Ground;
		FFileHelper::SaveArrayToFile(Bytes, *Path);
	}
}

void APath::DrapeOnTerrain(bool bForceResample)
{
	if (!PathDrape::CVarEnabled.GetValueOnGameThread() || !SplinePath || !GetWorld()) return;
	ACesiumGeoreference* Georef = Georeference.Get();
	const int32 NumPts = SplinePath->GetNumberOfSplinePoints();
	if (!Georef || NumPts < 2 || NumPts != RacePath.Points.Num()) return;

	// Reference : position des points avant tout drape (GPS + geoide + ZOffset), et position de l'acteur a ce moment.
	// Le drape repart toujours de la, donc l'appliquer plusieurs fois donne le meme resultat
	if (DrapeBaseLLH.Num() != NumPts)
	{
		DrapeBaseLLH.SetNumUninitialized(NumPts);
		for (int32 i = 0; i < NumPts; ++i)
		{
			DrapeBaseLLH[i] = Georef->TransformUnrealPositionToLongitudeLatitudeHeight(SplinePath->GetLocationAtSplinePoint(i, ESplineCoordinateSpace::World));
		}
		// En (lon, lat, hauteur) : la position Unreal change a chaque deplacement de l'origine (MoveToRace)
		DrapeActorRef = Georef->TransformUnrealPositionToLongitudeLatitudeHeight(GetActorLocation());
	}

	// Requetes : chaque point GPS (alpha 0) puis des points intermediaires sur la corde vers le suivant
	const float StepM = FMath::Max(PathDrape::CVarStep.GetValueOnGameThread(), 2.f);
	DrapeQuery.Reset();
	DrapeQueryPoint.Reset();
	DrapeQueryAlpha.Reset();
	for (int32 i = 0; i < NumPts; ++i)
	{
		const FRacePathPoint& A = RacePath.Points[i];
		DrapeQuery.Add(FVector(A.lon, A.lat, A.ele));
		DrapeQueryPoint.Add(i);
		DrapeQueryAlpha.Add(0.f);
		if (i + 1 == NumPts) break;
		const FRacePathPoint& B = RacePath.Points[i + 1];
		const double Dx = (B.lon - A.lon) * 111320.0 * FMath::Cos(FMath::DegreesToRadians(A.lat));
		const double Dy = (B.lat - A.lat) * 110540.0;
		const int32 Steps = FMath::CeilToInt(FMath::Sqrt(Dx * Dx + Dy * Dy) / StepM);
		for (int32 k = 1; k < Steps; ++k)
		{
			const double T = double(k) / Steps;
			DrapeQuery.Add(FVector(FMath::Lerp(double(A.lon), double(B.lon), T), FMath::Lerp(double(A.lat), double(B.lat), T), A.ele));
			DrapeQueryPoint.Add(i);
			DrapeQueryAlpha.Add(float(T));
		}
	}

	// Cache : hauteurs du sol par requete (NoGround = pas encore mesuree), cle = course + positions + pas
	uint32 Hash = FCrc::MemCrc32(&StepM, sizeof(StepM));
	for (const FVector& Q : DrapeQuery)
	{
		const double LonLat[2] = { Q.X, Q.Y };
		Hash = FCrc::MemCrc32(LonLat, sizeof(LonLat), Hash);
	}
	DrapeCachePath = FPaths::ProjectSavedDir() / TEXT("PathDrape") / FString::Printf(TEXT("Race_%lld_%08x.bin"), RaceId, Hash);
	DrapeGround.Init(PathDrape::NoGround, DrapeQuery.Num());
	if (!bForceResample)
	{
		TArray<uint8> Bytes;
		if (FFileHelper::LoadFileToArray(Bytes, *DrapeCachePath, FILEREAD_Silent))
		{
			TArray<double> Cached;
			FMemoryReader Reader(Bytes);
			Reader << Cached;
			if (!Reader.IsError() && Cached.Num() == DrapeQuery.Num()) DrapeGround = MoveTemp(Cached);
		}
	}

	// Ce qui manque encore, demande par paquets dans l'ordre du trace
	DrapeMissing.Reset();
	for (int32 q = 0; q < DrapeGround.Num(); ++q)
	{
		if (DrapeGround[q] == PathDrape::NoGround) DrapeMissing.Add(q);
	}
	++DrapeGeneration;
	UE_LOG(LogTemp, Log, TEXT("Path %lld : drape, %d/%d hauteurs en cache, %d a demander"), RaceId, DrapeQuery.Num() - DrapeMissing.Num(), DrapeQuery.Num(), DrapeMissing.Num());
	PathDrape::PendingApply.Remove(this);
	if (DrapeMissing.Num() < DrapeQuery.Num()) ApplyDrape();
	RequestNextDrapeChunk(DrapeGeneration);
}

void APath::RequestNextDrapeChunk(int32 Generation)
{
	if (Generation != DrapeGeneration || DrapeMissing.IsEmpty() || !GetWorld()) return;
	ACesium3DTileset* Tileset = PathDrape::FindGroundTileset(GetWorld());
	if (!Tileset)
	{
		UE_LOG(LogTemp, Warning, TEXT("Path %lld : pas de tileset Cesium, drape incomplet"), RaceId);
		return;
	}
	const int32 Count = FMath::Min(DrapeMissing.Num(), FMath::Max(PathDrape::CVarChunk.GetValueOnGameThread(), 50));
	TArray<int32> Indices(DrapeMissing.GetData(), Count);
	DrapeMissing.RemoveAt(0, Count, EAllowShrinking::No);
	TArray<FVector> Query;
	Query.Reserve(Count);
	for (const int32 q : Indices) Query.Add(DrapeQuery[q]);

	const double StartTime = FPlatformTime::Seconds();
	TWeakObjectPtr<APath> WeakThis(this);
	Tileset->SampleHeightMostDetailed(Query, FCesiumSampleHeightMostDetailedCallback::CreateLambda(
		[WeakThis, Generation, Indices, StartTime](ACesium3DTileset*, const TArray<FCesiumSampleHeightResult>& Results, const TArray<FString>& Warnings)
		{
			APath* Self = WeakThis.Get();
			if (!Self || Generation != Self->DrapeGeneration) return;
			int32 Ok = 0;
			for (int32 k = 0; k < Indices.Num() && k < Results.Num(); ++k)
			{
				if (Results[k].SampleSuccess)
				{
					Self->DrapeGround[Indices[k]] = Results[k].LongitudeLatitudeHeight.Z;
					++Ok;
				}
				else
				{
					Self->DrapeGround[Indices[k]] = PathDrape::NoSample;
				}
			}
			if (Warnings.Num() > 0) UE_LOG(LogTemp, Warning, TEXT("Path %lld : drape, %s"), Self->RaceId, *Warnings[0]);
			UE_LOG(LogTemp, Log, TEXT("Path %lld : drape, paquet %d/%d hauteurs en %.1f s, reste %d"),
				Self->RaceId, Ok, Indices.Num(), FPlatformTime::Seconds() - StartTime, Self->DrapeMissing.Num());
			PathDrape::SaveCache(Self->DrapeCachePath, Self->DrapeGround);
			if (Ok > 0)
			{
				if (Self->bPathShown) Self->ApplyDrape();
				else PathDrape::PendingApply.Add(Self);
			}
			Self->RequestNextDrapeChunk(Generation);
		}));
}

void APath::ApplyDrape()
{
	ACesiumGeoreference* Georef = Georeference.Get();
	const int32 NumPts = SplinePath ? SplinePath->GetNumberOfSplinePoints() : 0;
	if (!Georef || NumPts < 2 || DrapeBaseLLH.Num() != NumPts || DrapeGround.Num() != DrapeQueryPoint.Num()) return;

	const bool bSnap = PathDrape::CVarSnap.GetValueOnGameThread() != 0;
	const double Clearance = FMath::Max(PathDrape::CVarClearance.GetValueOnGameThread(), 0.f);
	const double MaxShift = FMath::Max(PathDrape::CVarMaxShift.GetValueOnGameThread(), 1.f);
	const double Slope = FMath::Max(PathDrape::CVarRamp.GetValueOnGameThread(), 1.f) / 100.0;
	// Distance le long du trace GPS d'origine (le spline actuel peut deja etre drape)
	TArray<double> DistM;
	DistM.SetNumZeroed(NumPts);
	for (int32 i = 1; i < NumPts; ++i)
	{
		const FVector& A = DrapeBaseLLH[i - 1];
		const FVector& B = DrapeBaseLLH[i];
		const double Dx = (B.X - A.X) * 111320.0 * FMath::Cos(FMath::DegreesToRadians(A.Y));
		const double Dy = (B.Y - A.Y) * 110540.0;
		DistM[i] = DistM[i - 1] + FMath::Sqrt(Dx * Dx + Dy * Dy);
	}
	auto DistM_At = [&DistM](int32 i) { return DistM[i]; };

	// 0) Sol filtre : mediane sur 5 echantillons voisins (+-20 m a 10 m de pas). Un arbre, un rocher ou un artefact
	// de tuile isole donnait un pic de 15 a 20 m qui soulevait tout le troncon en arche
	const int32 NumQ = DrapeGround.Num();
	TArray<double> Ground;
	Ground.Init(PathDrape::NoGround, NumQ);
	{
		TArray<double, TInlineAllocator<5>> Window;
		for (int32 q = 0; q < NumQ; ++q)
		{
			if (DrapeGround[q] <= PathDrape::NoGround) continue;
			Window.Reset();
			for (int32 k = FMath::Max(0, q - 2); k <= FMath::Min(NumQ - 1, q + 2); ++k)
			{
				if (DrapeGround[k] > PathDrape::NoGround) Window.Add(DrapeGround[k]);
			}
			Window.Sort();
			Ground[q] = Window.Num() >= 3 ? Window[Window.Num() / 2] : DrapeGround[q];
		}
	}
	auto Valid = [&](int32 q, double RefHeight)
	{
		return Ground[q] > PathDrape::NoGround && FMath::Abs(Ground[q] + Clearance - RefHeight) <= MaxShift;
	};

	// 1) Hauteur de chaque point : sol + marge (snap), ou au moins sol + marge (montee seule)
	TArray<double> H;
	TArray<bool> Measured;
	H.SetNumUninitialized(NumPts);
	Measured.Init(false, NumPts);
	for (int32 i = 0; i < NumPts; ++i) H[i] = DrapeBaseLLH[i].Z;
	for (int32 q = 0; q < NumQ; ++q)
	{
		const int32 I = DrapeQueryPoint[q];
		if (DrapeQueryAlpha[q] > 0.f || !H.IsValidIndex(I) || !Valid(q, DrapeBaseLLH[I].Z)) continue;
		const double Target = Ground[q] + Clearance;
		H[I] = bSnap ? Target : FMath::Max(DrapeBaseLLH[I].Z, Target);
		Measured[I] = true;
	}
	// Point sans mesure (echec Cesium, echantillon rejete, paquet pas encore arrive) : il prend l'ecart au GPS
	// interpole entre ses voisins mesures, au lieu de rester a l'altitude GPS (pic de 30 m)
	{
		int32 Prev = INDEX_NONE;
		for (int32 i = 0; i <= NumPts; ++i)
		{
			if (i < NumPts && !Measured[i]) continue;
			const int32 Next = i < NumPts ? i : INDEX_NONE;
			if (Prev == INDEX_NONE && Next == INDEX_NONE) break;
			const double OffPrev = Prev != INDEX_NONE ? H[Prev] - DrapeBaseLLH[Prev].Z : H[Next] - DrapeBaseLLH[Next].Z;
			const double OffNext = Next != INDEX_NONE ? H[Next] - DrapeBaseLLH[Next].Z : OffPrev;
			const double D0 = Prev != INDEX_NONE ? DistM_At(Prev) : 0.0;
			const double D1 = Next != INDEX_NONE ? DistM_At(Next) : 0.0;
			for (int32 j = (Prev == INDEX_NONE ? 0 : Prev + 1); j < (Next == INDEX_NONE ? NumPts : Next); ++j)
			{
				const double A = (Prev != INDEX_NONE && Next != INDEX_NONE && D1 > D0) ? (DistM_At(j) - D0) / (D1 - D0) : 0.0;
				const double Off = FMath::Lerp(OffPrev, OffNext, FMath::Clamp(A, 0.0, 1.0));
				H[j] = bSnap ? DrapeBaseLLH[j].Z + Off : FMath::Max(DrapeBaseLLH[j].Z, DrapeBaseLLH[j].Z + Off);
			}
			Prev = Next;
		}
	}

	// 2) Cordes qui passent sous le sol entre deux points : on monte les deux extremites
	TArray<double> Lift;
	Lift.Init(0.0, NumPts);
	for (int32 q = 0; q < NumQ; ++q)
	{
		const int32 I = DrapeQueryPoint[q];
		const float T = DrapeQueryAlpha[q];
		if (T <= 0.f || I + 1 >= NumPts) continue;
		const double Chord = FMath::Lerp(H[I], H[I + 1], double(T));
		if (!Valid(q, Chord)) continue;
		const double Deficit = Ground[q] + Clearance - Chord;
		if (Deficit > 0.0)
		{
			Lift[I] = FMath::Max(Lift[I], Deficit);
			Lift[I + 1] = FMath::Max(Lift[I + 1], Deficit);
		}
	}
	// 3) Rampes de pente bornee autour des points remontes (dilatation aller-retour), jamais vers le bas
	for (int32 i = 1; i < NumPts; ++i) Lift[i] = FMath::Max(Lift[i], Lift[i - 1] - Slope * (DistM[i] - DistM[i - 1]));
	for (int32 i = NumPts - 2; i >= 0; --i) Lift[i] = FMath::Max(Lift[i], Lift[i + 1] - Slope * (DistM[i + 1] - DistM[i]));

	// Kms : leur position sur le trace, relevee avant de bouger le spline
	TArray<TPair<AKm*, float>> KmKeys;
	for (const TObjectPtr<AKm>& Km : KmsArray)
	{
		if (IsValid(Km)) KmKeys.Emplace(Km.Get(), SplinePath->FindInputKeyClosestToWorldLocation(Km->GetActorLocation()));
	}

	// Le decalage ZOffset regie applique depuis (AddActorWorldOffset) est conserve
	// (ecart de hauteur de l'acteur depuis la reference, independant de l'origine du georeference)
	PathDrape::PendingApply.Remove(this);
	const double ActorShiftM = Georef->TransformUnrealPositionToLongitudeLatitudeHeight(GetActorLocation()).Z - DrapeActorRef.Z;
	double SumShift = 0.0;
	for (int32 i = 0; i < NumPts; ++i)
	{
		const double Final = H[i] + Lift[i];
		SumShift += Final - DrapeBaseLLH[i].Z;
		const FVector P = Georef->TransformLongitudeLatitudeHeightPositionToUnreal(FVector(DrapeBaseLLH[i].X, DrapeBaseLLH[i].Y, Final + ActorShiftM));
		SplinePath->SetLocationAtSplinePoint(i, P, ESplineCoordinateSpace::World, false);
		SlopePath->SetLocationAtSplinePoint(i, P, ESplineCoordinateSpace::World, false);
	}
	SplinePath->UpdateSpline();
	SlopePath->UpdateSpline();
	UE_LOG(LogTemp, Log, TEXT("Path %lld : drape applique (%s), ecart moyen au GPS %.1f m"), RaceId, bSnap ? TEXT("pose au sol") : TEXT("montee seule"), SumShift / NumPts);

	// Tube : un spline mesh par paire de points consecutifs, dans le meme ordre pour le trace et la pente
	const float TotalLen = FMath::Max(SplinePath->GetSplineLength(), 1.f);
	auto Refit = [](USplineMeshComponent* SMC, const USplineComponent* Spline, int32 A)
	{
		const FVector P0 = Spline->GetLocationAtSplinePoint(A, ESplineCoordinateSpace::Local);
		const FVector P1 = Spline->GetLocationAtSplinePoint(A + 1, ESplineCoordinateSpace::Local);
		SMC->SetStartAndEnd(P0, Spline->GetTangentAtSplinePoint(A, ESplineCoordinateSpace::Local), P1, Spline->GetTangentAtSplinePoint(A + 1, ESplineCoordinateSpace::Local), true);
		SMC->SetCustomPrimitiveDataVector3(2, P0);
		SMC->SetCustomPrimitiveDataVector3(6, P1);
	};
	if (PathSplineMeshes.Num() == NumPts - 1)
	{
		for (int32 i = 0; i < PathSplineMeshes.Num(); ++i)
		{
			if (USplineMeshComponent* SMC = PathSplineMeshes[i].Get())
			{
				Refit(SMC, SplinePath, i);
				const float StartDist = SplinePath->GetDistanceAlongSplineAtSplinePoint(i);
				SMC->SetCustomPrimitiveDataFloat(0, StartDist / TotalLen);
				SMC->SetCustomPrimitiveDataFloat(1, (SplinePath->GetDistanceAlongSplineAtSplinePoint(i + 1) - StartDist) / TotalLen);
			}
		}
	}
	if (SlopeSplineMeshes.Num() == NumPts - 1)
	{
		for (int32 i = 0; i < SlopeSplineMeshes.Num(); ++i)
		{
			if (USplineMeshComponent* SMC = SlopeSplineMeshes[i].Get()) Refit(SMC, SlopePath, i);
		}
	}

	// Checkpoints poses sur les points GPS, et rail du travelling qui passe par eux
	LockedPoints.Reset();
	for (int32 i = 0; i < NumPts; ++i)
	{
		const FRaceCheckpoint& Datas = RacePath.Points[i].datas;
		if (Datas.name.IsEmpty()) continue;
		const FVector P = SplinePath->GetLocationAtSplinePoint(i, ESplineCoordinateSpace::World);
		LockedPoints.Add(P);
		if (CheckpointSubsystem)
		{
			if (AActor* Checkpoint = CheckpointSubsystem->GetCheckpointActor(RaceId, Datas.checkpointId)) Checkpoint->SetActorLocation(P);
		}
	}
	for (const TPair<AKm*, float>& Pair : KmKeys)
	{
		Pair.Key->SetActorLocation(SplinePath->GetLocationAtSplineInputKey(Pair.Value, ESplineCoordinateSpace::World));
	}
	PathFly::BuildRail(SplinePath, TravelPath, ToleranceMeters, LockedPoints, SampleStepMeters);
	DistanceCm = FMath::Clamp(DistanceCm, 0.f, TravelPath->GetSplineLength());

	// Morceaux de trace de la regie (segments) : reconstruits sur le spline cale
	if (UPathSegmentsComponent* SegmentsComp = FindComponentByClass<UPathSegmentsComponent>())
	{
		SegmentsComp->Refresh();
	}
}
