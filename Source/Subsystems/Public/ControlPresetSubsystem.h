// Copyright LTVProd 2026 All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "EnhancedActionKeyMapping.h"
#include "InputModifiers.h"
#include "Interfaces/IHttpRequest.h"
#include "ControlPresetSubsystem.generated.h"

class UInputMappingContext;

/**
 * @brief Met la valeur d'un contrôle de manette (zone morte, courbe, échelle) sur l'axe attendu par l'action.
 * @note Ne sert qu'aux presets non natifs : les affectations d'origine gardent leurs propres modificateurs.
 *       Réglages en UPROPERTY : Enhanced Input duplique les modificateurs en activant les affectations,
 *       et DuplicateObject ne recopie que les propriétés réfléchies.
 */
UCLASS(NotBlueprintable)
class SUBSYSTEMS_API UInputModifierControlPreset : public UInputModifier
{
	GENERATED_BODY()

public:
	/** Échelle signée (1 = valeur du contrôle). */
	UPROPERTY()
	float Scale = 1.f;
	/** Axe de sortie : 0 = X, 1 = Y, 2 = Z. */
	UPROPERTY()
	int32 OutputAxis = 0;
	UPROPERTY()
	float DeadZone = 0.f;
	/** Zone morte de chaque axe du stick, avant la zone radiale : une petite déviation de l'autre axe est ignorée. */
	UPROPERTY()
	float AxisDeadZone = 0.f;
	UPROPERTY()
	float Expo = 1.f;
	/** Autre axe du même stick, pour une zone morte radiale. Invalide hors stick. */
	UPROPERTY()
	FKey PairedKey;
	/** Sortie minimale : compense la zone morte portée par l'action IA_Moves. */
	UPROPERTY()
	float OutputOffset = 0.f;

protected:
	virtual FInputActionValue ModifyRaw_Implementation(const UEnhancedPlayerInput* PlayerInput, FInputActionValue CurrentValue, float DeltaTime) override;
};

/** Affectations d'origine d'un contexte, telles que lues dans l'asset. */
USTRUCT()
struct FControlPresetContext
{
	GENERATED_BODY()

	UPROPERTY()
	TObjectPtr<UInputMappingContext> Context;

	UPROPERTY()
	TArray<FEnhancedActionKeyMapping> Original;
};

/**
 * @brief Preset de commandes de la manette, choisi dans la régie (onglet Commandes).
 * @note "native": true = assets d'origine, rien n'est reconstruit. Sinon les affectations manette de IMC_Moves,
 *       IMC_Look et IMC_Animation sont réécrites en mémoire ; clavier et souris ne changent jamais.
 *       Rien par image. Contrat : docs/COMMANDES.md du dépôt de la régie.
 */
UCLASS()
class SUBSYSTEMS_API UControlPresetSubsystem : public UGameInstanceSubsystem
{
	GENERATED_BODY()

public:
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;

	/** Applique le JSON d'un preset. false = JSON inutilisable, commandes inchangées. */
	bool ApplyPresetJson(const FString& PresetName, const FString& Json);

	/** Commandes d'origine des assets en place. */
	bool IsNative() const { return bNative; }

	/**
	 * Applique le réglage de vitesse de la caméra libre, commun à tous les presets :
	 * {"mode":"fixe"|"altitude","ms":30}. false = JSON inutilisable, vitesse inchangée.
	 */
	bool ApplySpeedJson(const FString& Json);

	/** Vitesse fixe de la caméra libre en m/s (avant le multiplicateur X/B). 0 = vitesse selon l'altitude. */
	float GetFixedSpeed() const { return FixedSpeed; }

private:
	void RequestCurrentPreset();
	void CancelRequest();
	bool LoadContexts();
	void RestoreOriginals();

	/** Dans l'ordre : Moves, Look, Animation. Vide tant qu'aucun preset non natif n'a été appliqué. */
	UPROPERTY()
	TArray<FControlPresetContext> Contexts;

	TSharedPtr<IHttpRequest, ESPMode::ThreadSafe> ActiveRequest;
	FDelegateHandle PostWorldInitHandle;
	bool bStartupDone = false;
	bool bNative = true;
	/** 0 = selon l'altitude, le comportement d'avant tant que la régie n'a rien envoyé. */
	float FixedSpeed = 0.f;

	/** Lit un objet vitesse ; false si le mode est inconnu. */
	bool ReadSpeed(const class FJsonObject& Speed);
};
