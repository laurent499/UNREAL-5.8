// All Rights Reserved

#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "PawnSpeedSubsystem.generated.h"

/**
 * Vitesse de la camera libre (TrailDynamicPawn) previsible : elle suit la distance au relief le plus proche,
 * sous la camera ou devant elle dans le sens du deplacement, lissee a la meme vitesse a la montee et a la descente.
 * Remplace la vitesse dynamique du blueprint, qui dependait de l'angle de vue et changeait par a-coups.
 * La courbe Cesium du pawn (MovementCurve) et le multiplicateur X/B (SpeedMultiplier) restent ceux du blueprint.
 * En mode vitesse fixe (régie, UControlPresetSubsystem::GetFixedSpeed), la vitesse ne dépend plus du relief.
 * CVar ts.PawnSpeed.Mode : 1 = ce calcul, 0 = vitesse dynamique d'origine du blueprint.
 */
UCLASS()
class TRAILSIMULATOR_API UPawnSpeedSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;

private:
	/** Rend au pawn suivi sa vitesse dynamique d'origine. */
	void Release();

	TWeakObjectPtr<APawn> Pawn;
	TWeakObjectPtr<class ACesiumGeoreference> Georeference;
	/** Valeur d'origine de bEnableDynamicSpeed sur le pawn suivi. */
	bool bOriginalDynamic = true;
	/** Distance au relief lissee, en log (cm). Negative tant qu'aucune mesure. */
	double SmoothedLog = -1.0;
	/** Derniere distance au relief mesuree (cm). */
	double LastClearance = 0.0;
};
