// All Rights Reserved

#pragma once

#include "CoreMinimal.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "TrailSharedTypes.h"
#include "Interfaces/IHttpRequest.h"
#include "WeatherSubsystem.generated.h"

DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(
	FOnWeatherGathered,
	FOpenWeatherResponse,
	WeatherResponse);

USTRUCT()
struct FWeatherResult
{
	GENERATED_BODY()

	FString RequestKey;          // pour debug / tracking
	bool bSuccess = false;
	int32 HttpCode = -1;
	FString Error;

	FOpenWeatherResponse Data;
	/** Heure du releve (UTC) : celle de l'appel d'origine quand la reponse vient du cache */
	FDateTime ReceivedUtc;
	/** Reponse servie depuis le cache, sans appel a OpenWeather */
	bool bFromCache = false;
};

/**
 * @brief Subsystem de gestion de la récupération/mise à jour des datas météo
 */
UCLASS()
class SUBSYSTEMS_API UWeatherSubsystem : public UGameInstanceSubsystem
{
	GENERATED_BODY()
	
public:
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;
	/**
	 * @brief Triggers the request to the API
	 * @param WeatherEndpoint 
	 */
	// void PerformHttpRequestForWeather(FString ObjectName, const FString& WeatherEndpoint);
	using FWeatherCallback = TUniqueFunction<void(FWeatherResult&&)>;

	/**
	 * @brief Releve OpenWeather d'un point, servi depuis le cache tant qu'il a moins de
	 *        max(MinRefreshSeconds, MaxAgeSeconds) ; plafonne a MaxCallsPerHour / MaxCallsPerDay
	 */
	void PerformHttpRequestForWeather(
		const FString& RequestKey,
		const FString& WeatherEndpoint,
		FWeatherCallback&& OnCompleted,
		double MaxAgeSeconds = 0.0);
	
	FOnWeatherGathered OnWeatherGathered;

	/** Lit lat/lon dans une URL OpenWeather ; false si absents */
	static bool ParseLatLon(const FString& WeatherEndpoint, double& OutLat, double& OutLon);

	/** Appels reellement envoyes a OpenWeather sur la derniere heure (glissante) / depuis minuit (heure locale) */
	int32 GetCallsLastHour() const;
	int32 GetCallsToday() const;

	/** Plafonds durs : au-dela, on ressert le dernier releve en cache (forfait OpenWeather 1000/jour) */
	static constexpr int32 MaxCallsPerHour = 40;
	static constexpr int32 MaxCallsPerDay = 1000;
	/** Un meme point (arrondi a 0,01 degre, ~1 km) n'est pas reinterroge avant ce delai */
	static constexpr double MinRefreshSeconds = 600.0;

	/** Cle de cache : position arrondie a 0,01 degre, ou l'URL entiere si elle n'a pas de lat/lon */
	static FString MakeCacheKey(const FString& WeatherEndpoint);

private:
	void PruneCallLog();
	/** Heures des appels gardees dans Saved/OpenWeatherCalls.json : le compteur et le plafond
	 *  journalier survivent a une relance d'Unreal */
	static FString CallLogPath();
	/** Minuit du jour courant (heure locale), exprime en UTC */
	static FDateTime TodayStartUtc();
	void LoadCallLog();
	void SaveCallLog() const;
	void Deliver(const FString& RequestKey, const FOpenWeatherResponse& Data, const FDateTime& ReceivedUtc, TSharedRef<FWeatherCallback, ESPMode::ThreadSafe> Callback);

	struct FCachedWeather
	{
		FOpenWeatherResponse Data;
		FDateTime ReceivedUtc;
	};
	TMap<FString, FCachedWeather> WeatherCache;
	/** Demandes en attente d'un appel deja parti pour le meme point */
	TMap<FString, TArray<TPair<FString, TSharedRef<FWeatherCallback, ESPMode::ThreadSafe>>>> PendingCallbacks;
	/** Heures (UTC) des appels envoyes depuis minuit (heure locale) et sur la derniere heure */
	TArray<FDateTime> CallLog;

	FOpenWeatherResponse WeatherResponse;
	UPROPERTY()
	FRaceSetup CurrentRaceSetup;
	UPROPERTY()
	TObjectPtr<class URaceSubsystem> RaceSubsystem;
	UFUNCTION()
	void SetRaceSetup(int64 RaceID, FRaceSetup NewRaceSetup);
	
	TMap<FString, TSharedRef<IHttpRequest, ESPMode::ThreadSafe>> ActiveWeatherRequests;
};
