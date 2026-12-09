// Copyright LTVProd 2026 All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "Containers/Ticker.h"
#include "Interfaces/IHttpRequest.h"
#include "RegieLinkSubsystem.generated.h"

/**
 * @brief Lien entre ce poste Unreal et sa régie : le poste s'annonce au serveur toutes les 10 s.
 * @note Le serveur retient l'adresse d'où vient l'annonce et y envoie les commandes (:8200) et les
 *       requêtes Remote Control (:30010) de la régie. Sans régie ni clé, rien n'est envoyé : le poste
 *       se comporte comme avant.
 *
 * Régie, clé et serveur, lus dans cet ordre :
 *  - ligne de commande : -Regie=3 -RegieKey=xxxx -RegieServer=http://192.168.88.10:5050
 *    (mémorisés dans GameUserSettings.ini, section [RegieLink], pour les lancements suivants) ;
 *  - GameUserSettings.ini [RegieLink] ;
 *  - l'URL principale du .sav (…/regie/2/) pour la régie et le serveur.
 * Une régie donnée en ligne de commande remplace aussi l'URL principale (lecture des courses,
 * templates, styles, preset manette) : http://serveur/regie/3/.
 * Ports annoncés : -CommandPort= (8200 par défaut) et -RCPort= (30010 par défaut).
 * Contrat côté régie : app/routers/regies.py.
 */
UCLASS()
class SUBSYSTEMS_API URegieLinkSubsystem : public UGameInstanceSubsystem
{
	GENERATED_BODY()

public:
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;

	/**
	 * Applique la régie choisie au lancement à l'URL principale lue dans le .sav.
	 * @return true si l'URL a été remplacée (régie et serveur connus).
	 */
	static bool OverrideMainURL(FString& InOutMainURL);

	UFUNCTION(BlueprintPure, Category="Regie")
	FString GetRegieId() const { return RegieId; }

	UFUNCTION(BlueprintPure, Category="Regie")
	FString GetRegieName() const { return RegieName; }

	/** Dernière annonce acceptée par le serveur il y a moins de 30 s. */
	UFUNCTION(BlueprintPure, Category="Regie")
	bool IsLinked() const;

	/** Sortie SRT renseignée pour la régie dans la page Régies (vide = celle de la map ou de -SRTURL). */
	UFUNCTION(BlueprintPure, Category="Regie")
	FString GetRegieSRT() const { return RegieSRT; }

	/** Valeurs proposées par l'écran de démarrage : ligne de commande, sinon saisie de la session, sinon ini, sinon URL du .sav. */
	static void GetStartupValues(const FString& MainURL, FString& OutRegie, FString& OutKey, FString& OutServer, FString& OutSRT);

	/**
	 * Valeurs saisies dans l'écran de démarrage : valent pour cette session (URL principale, annonce),
	 * et sont mémorisées dans GameUserSettings.ini si bSave. La ligne de commande reste prioritaire.
	 */
	void ApplyStartupValues(const FString& InRegie, const FString& InKey, const FString& InServer, const FString& InSRT, bool bSave);

	/** "192.168.88.10" ou "192.168.88.10:5050" -> http://192.168.88.10:5050 (sans / final). */
	static FString NormalizeServer(const FString& Input);

	/** Sortie SRT à utiliser : -SRTURL=, sinon saisie de la session, sinon ini. Vide = celle de la map. */
	static FString GetSRTOverride();

	/** Pas d'écran de démarrage : régie donnée en ligne de commande (-Regie=) ou -NoRegieMenu. */
	static bool SkipStartupScreen();

private:
	struct FRegieConfig
	{
		FString RegieId;
		FString Key;
		FString Server;		// http://hote:5050, sans / final
	};
	static FRegieConfig ResolveConfig(const FString& MainURL);
	void StartAnnouncing();

	/** Saisie de l'écran de démarrage pour la session en cours (avant le .sav et l'ini). */
	static FRegieConfig SessionConfig;
	static FString SessionSRT;
	static bool bHasSession;
	static bool SplitMainURL(const FString& MainURL, FString& OutServer, FString& OutRegie);

	bool Tick(float DeltaTime);
	void SendHello();
	void CancelRequest();

	FString RegieId;
	FString Key;
	FString Server;
	FString RegieName;
	FString RegieSRT;
	int32 CommandPort = 8200;
	int32 RCPort = 30010;

	double LastAcceptedTime = 0.0;
	int32 LastErrorCode = 0;	// pour ne signaler qu'une fois la même erreur

	FTSTicker::FDelegateHandle TickerHandle;
	TSharedPtr<IHttpRequest, ESPMode::ThreadSafe> ActiveRequest;

	static constexpr float HelloIntervalSeconds = 10.f;
	static constexpr double LinkedTimeoutSeconds = 30.0;
};
