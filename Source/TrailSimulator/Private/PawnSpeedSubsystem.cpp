// All Rights Reserved

#include "PawnSpeedSubsystem.h"
#include "CesiumGeoreference.h"
#include "ControlPresetSubsystem.h"
#include "Engine/GameInstance.h"
#include "Curves/CurveFloat.h"
#include "Engine/World.h"
#include "GameFramework/FloatingPawnMovement.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "Kismet/GameplayStatics.h"
#include "UObject/UnrealType.h"

static TAutoConsoleVariable<int32> CVarPawnSpeedMode(
	TEXT("ts.PawnSpeed.Mode"),
	1,
	TEXT("Vitesse de la camera libre. 1 : suit la distance au relief sous la camera et devant elle, lissee (stable a hauteur egale). 0 : vitesse dynamique d'origine du blueprint."));

static TAutoConsoleVariable<float> CVarPawnSpeedSmooth(
	TEXT("ts.PawnSpeed.Smooth"),
	0.5f,
	TEXT("Temps de lissage de la vitesse de la camera libre, en secondes (identique a la montee et a la descente)."));

namespace PawnSpeed
{
	/** Plus petite distance au relief prise en compte : 1 m. */
	constexpr double MinClearance = 100.0;
	/** Portee des mesures : 100 km. */
	constexpr double MaxTrace = 1.0e7;

	template <typename T>
	T* Prop(const UObject* Object, const TCHAR* Name)
	{
		return FindFProperty<T>(Object->GetClass(), Name);
	}
}

void UPawnSpeedSubsystem::Tick(float DeltaTime)
{
	UWorld* World = GetWorld();
	const APlayerController* PC = UGameplayStatics::GetPlayerController(World, 0);
	APawn* Current = PC ? PC->GetPawn() : nullptr;
	if (Current != Pawn.Get())
	{
		Release();
		SmoothedLog = -1.0;
		const FBoolProperty* Dynamic = Current ? PawnSpeed::Prop<FBoolProperty>(Current, TEXT("bEnableDynamicSpeed")) : nullptr;
		if (!Dynamic) { Pawn.Reset(); return; }
		Pawn = Current;
		bOriginalDynamic = Dynamic->GetPropertyValue_InContainer(Current);
	}
	if (!Pawn.IsValid()) return;

	const FBoolProperty* Dynamic = PawnSpeed::Prop<FBoolProperty>(Current, TEXT("bEnableDynamicSpeed"));
	if (CVarPawnSpeedMode.GetValueOnGameThread() == 0 || !bOriginalDynamic)
	{
		Dynamic->SetPropertyValue_InContainer(Current, bOriginalDynamic);
		SmoothedLog = -1.0;
		return;
	}
	// Le blueprint ne touche plus a MaxSpeed : ce subsystem le remplace
	Dynamic->SetPropertyValue_InContainer(Current, false);

	UFloatingPawnMovement* Movement = Cast<UFloatingPawnMovement>(Current->GetMovementComponent());
	const FObjectProperty* CurveProp = PawnSpeed::Prop<FObjectProperty>(Current, TEXT("MovementCurve"));
	const UCurveFloat* Curve = CurveProp ? Cast<UCurveFloat>(CurveProp->GetObjectPropertyValue_InContainer(Current)) : nullptr;
	if (!Movement || !Curve) return;

	double Multiplier = 1.0;
	if (const FDoubleProperty* Mult = PawnSpeed::Prop<FDoubleProperty>(Current, TEXT("SpeedMultiplier")))
	{
		Multiplier = Mult->GetPropertyValue_InContainer(Current);
	}

	// Mode vitesse fixe choisi en régie (commun à tous les presets) : seulement changée par X/B
	const UControlPresetSubsystem* Presets = World->GetGameInstance() ? World->GetGameInstance()->GetSubsystem<UControlPresetSubsystem>() : nullptr;
	if (const float Fixed = Presets ? Presets->GetFixedSpeed() : 0.f; Fixed > 0.f)
	{
		Movement->MaxSpeed = Fixed * 100.f * Multiplier;
		Movement->Acceleration = FMath::Max(Movement->MaxSpeed * 4.f, 1000.f);
		SmoothedLog = -1.0;
		return;
	}

	if (!Georeference.IsValid())
	{
		Georeference = Cast<ACesiumGeoreference>(UGameplayStatics::GetActorOfClass(World, ACesiumGeoreference::StaticClass()));
		if (!Georeference.IsValid()) return;
	}

	FVector ViewLocation;
	FRotator ViewRotation;
	PC->GetPlayerViewPoint(ViewLocation, ViewRotation);
	const FVector Down = (Georeference->TransformEarthCenteredEarthFixedPositionToUnreal(FVector::ZeroVector) - ViewLocation).GetSafeNormal();

	FCollisionQueryParams Params(SCENE_QUERY_STAT(PawnSpeed), false, Current);
	FHitResult Hit;
	double Clearance = LastClearance;
	if (World->LineTraceSingleByChannel(Hit, ViewLocation, ViewLocation + Down * PawnSpeed::MaxTrace, ECC_Visibility, Params))
	{
		Clearance = Hit.Distance;
	}
	else if (LastClearance <= 0.0)
	{
		// Pas encore de relief charge : hauteur au-dessus de l'ellipsoide
		Clearance = Georeference->TransformUnrealPositionToLongitudeLatitudeHeight(ViewLocation).Z * 100.0;
	}
	// Relief devant, dans le sens du deplacement (pas du regard), regarde jusqu'a la hauteur sous la camera
	const FVector Velocity = Movement->Velocity;
	if (Clearance > PawnSpeed::MinClearance && Velocity.SizeSquared() > 1.0
		&& World->LineTraceSingleByChannel(Hit, ViewLocation, ViewLocation + Velocity.GetSafeNormal() * Clearance, ECC_Visibility, Params))
	{
		Clearance = FMath::Min(Clearance, Hit.Distance);
	}
	LastClearance = Clearance;

	// Lissage exponentiel en log : meme rythme relatif a la montee et a la descente, independant des images par seconde
	const double TargetLog = FMath::Loge(FMath::Max(Clearance, PawnSpeed::MinClearance));
	const double Tau = FMath::Max(0.01f, CVarPawnSpeedSmooth.GetValueOnGameThread());
	SmoothedLog = SmoothedLog < 0.0 ? TargetLog : SmoothedLog + (TargetLog - SmoothedLog) * (1.0 - FMath::Exp(-DeltaTime / Tau));

	Movement->MaxSpeed = Curve->GetFloatValue(FMath::Exp(SmoothedLog)) * Multiplier;
	Movement->Acceleration = FMath::Clamp(Movement->MaxSpeed * 5.f, 2.0e6f, 1.0e10f);
}

void UPawnSpeedSubsystem::Release()
{
	if (APawn* Old = Pawn.Get())
	{
		if (const FBoolProperty* Dynamic = PawnSpeed::Prop<FBoolProperty>(Old, TEXT("bEnableDynamicSpeed")))
		{
			Dynamic->SetPropertyValue_InContainer(Old, bOriginalDynamic);
		}
	}
	Pawn.Reset();
	LastClearance = 0.0;
}

TStatId UPawnSpeedSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UPawnSpeedSubsystem, STATGROUP_Tickables);
}

bool UPawnSpeedSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}
