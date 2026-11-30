// All Rights Reserved


#include "WeatherSubsystem.h"
#include "JsonObjectConverter.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonSerializer.h"
#include "HttpModule.h"
#include "Interfaces/IHttpResponse.h"
#include "RaceSubsystem.h"
#include "WorldUtils.h"

void UWeatherSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	Collection.InitializeDependency(URaceSubsystem::StaticClass());
	RaceSubsystem = FWorldUtils::GetGISubsystemOrLog<URaceSubsystem>(this, TEXT(__FUNCTION__), true);
	if (!RaceSubsystem) return;
	RaceSubsystem->OnRaceSetupDatasGathered.AddDynamic(this, &UWeatherSubsystem::SetRaceSetup);
}

void UWeatherSubsystem::Deinitialize()
{
	Super::Deinitialize();
	// for (auto& Pair : WeatherRequests)
	// {
	// 	TSharedPtr<IHttpRequest> Req = Pair.Value;
	// 	Req->OnProcessRequestComplete().Unbind();
	// 	Req->CancelRequest();	
	// }
	// WeatherRequests.Empty();
	
	RaceSubsystem = FWorldUtils::GetGISubsystemOrLog<URaceSubsystem>(this, TEXT(__FUNCTION__), true);
	if (!RaceSubsystem) return;
	RaceSubsystem->OnRaceSetupDatasGathered.RemoveDynamic(this, &UWeatherSubsystem::SetRaceSetup);
	
}

/**
 * @brief Convert OpenWeather
 * @param JsonString 
 * @param OutRoot 
 * @return 
 */
bool ConvertWeatherJson(const FString& JsonString, FOpenWeatherResponse& OutRoot)
{
	TSharedPtr<FJsonObject> Root;
	if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(JsonString), Root) || !Root.IsValid())
		return false;
	if (!FJsonObjectConverter::JsonObjectToUStruct(Root.ToSharedRef(), &OutRoot, 0, 0))
		return false;

	// "current.rain.1h" / "current.snow.1h" : absents quand il ne tombe rien
	const TSharedPtr<FJsonObject>* Current = nullptr;
	if (Root->TryGetObjectField(TEXT("current"), Current))
	{
		const TSharedPtr<FJsonObject>* Precip = nullptr;
		double Value = 0.0;
		if ((*Current)->TryGetObjectField(TEXT("rain"), Precip) && (*Precip)->TryGetNumberField(TEXT("1h"), Value))
			OutRoot.current.rain_1h = Value;
		if ((*Current)->TryGetObjectField(TEXT("snow"), Precip) && (*Precip)->TryGetNumberField(TEXT("1h"), Value))
			OutRoot.current.snow_1h = Value;
	}
	return true;
}

namespace
{
	bool GetQueryNumber(const FString& Url, const TCHAR* Name, double& Out)
	{
		int32 Question = INDEX_NONE;
		if (!Url.FindChar(TEXT('?'), Question)) return false;
		TArray<FString> Params;
		Url.Mid(Question + 1).ParseIntoArray(Params, TEXT("&"));
		for (const FString& Param : Params)
		{
			FString Key, Value;
			if (Param.Split(TEXT("="), &Key, &Value) && Key == Name && Value.IsNumeric())
			{
				Out = FCString::Atod(*Value);
				return true;
			}
		}
		return false;
	}
}

bool UWeatherSubsystem::ParseLatLon(const FString& WeatherEndpoint, double& OutLat, double& OutLon)
{
	return GetQueryNumber(WeatherEndpoint, TEXT("lat"), OutLat) && GetQueryNumber(WeatherEndpoint, TEXT("lon"), OutLon);
}

FString UWeatherSubsystem::MakeCacheKey(const FString& WeatherEndpoint)
{
	double Lat = 0.0, Lon = 0.0;
	return ParseLatLon(WeatherEndpoint, Lat, Lon) ? FString::Printf(TEXT("%.2f,%.2f"), Lat, Lon) : WeatherEndpoint;
}

void UWeatherSubsystem::PruneCallLog()
{
	const FDateTime DayAgo = FDateTime::UtcNow() - FTimespan::FromHours(24.0);
	CallLog.RemoveAll([&DayAgo](const FDateTime& T) { return T < DayAgo; });
}

int32 UWeatherSubsystem::GetCallsLastHour() const
{
	const FDateTime HourAgo = FDateTime::UtcNow() - FTimespan::FromHours(1.0);
	return CallLog.FilterByPredicate([&HourAgo](const FDateTime& T) { return T >= HourAgo; }).Num();
}

int32 UWeatherSubsystem::GetCallsLastDay() const
{
	const FDateTime DayAgo = FDateTime::UtcNow() - FTimespan::FromHours(24.0);
	return CallLog.FilterByPredicate([&DayAgo](const FDateTime& T) { return T >= DayAgo; }).Num();
}

void UWeatherSubsystem::Deliver(const FString& RequestKey, const FOpenWeatherResponse& Data, const FDateTime& ReceivedUtc,
	TSharedRef<FWeatherCallback, ESPMode::ThreadSafe> Callback)
{
	// Rendu au tick suivant, comme une vraie reponse : l'appelant n'est jamais rappele pendant sa propre demande
	AsyncTask(ENamedThreads::GameThread, [RequestKey, Data, ReceivedUtc, Callback]() mutable
	{
		FWeatherResult Result;
		Result.RequestKey = RequestKey;
		Result.bSuccess = true;
		Result.HttpCode = 200;
		Result.Data = Data;
		Result.ReceivedUtc = ReceivedUtc;
		Result.bFromCache = true;
		(*Callback)(MoveTemp(Result));
	});
}

void UWeatherSubsystem::PerformHttpRequestForWeather(
	const FString& RequestKey,
	const FString& WeatherEndpoint,
	FWeatherCallback&& OnCompleted,
	double MaxAgeSeconds)
{
	// Wrap dans un objet copiable (le delegate UE va copier la lambda)
	TSharedRef<FWeatherCallback, ESPMode::ThreadSafe> Callback =
		MakeShared<FWeatherCallback, ESPMode::ThreadSafe>(MoveTemp(OnCompleted));

	const FString CacheKey = MakeCacheKey(WeatherEndpoint);
	const FDateTime Now = FDateTime::UtcNow();

	// 1) Releve recent du meme point (~1 km) : pas d'appel
	const FCachedWeather* Cached = WeatherCache.Find(CacheKey);
	if (Cached && (Now - Cached->ReceivedUtc).GetTotalSeconds() < FMath::Max(MinRefreshSeconds, MaxAgeSeconds))
	{
		Deliver(RequestKey, Cached->Data, Cached->ReceivedUtc, Callback);
		return;
	}

	// 2) Un appel pour ce point est deja parti : on attend sa reponse
	if (TArray<TPair<FString, TSharedRef<FWeatherCallback, ESPMode::ThreadSafe>>>* Waiting = PendingCallbacks.Find(CacheKey))
	{
		Waiting->Emplace(RequestKey, Callback);
		return;
	}

	// 3) Plafonds atteints : dernier releve connu, meme ancien, sinon echec
	PruneCallLog();
	const int32 CallsHour = GetCallsLastHour();
	if (CallsHour >= MaxCallsPerHour || CallLog.Num() >= MaxCallsPerDay)
	{
		UE_LOG(LogTemp, Verbose, TEXT("[Weather] Plafond OpenWeather atteint (%d/%d heure, %d/%d jour) : %s sert le cache"),
			CallsHour, MaxCallsPerHour, CallLog.Num(), MaxCallsPerDay, *CacheKey);
		if (Cached)
		{
			Deliver(RequestKey, Cached->Data, Cached->ReceivedUtc, Callback);
		}
		else
		{
			FWeatherResult Result;
			Result.RequestKey = RequestKey;
			Result.Error = FString::Printf(TEXT("Plafond OpenWeather atteint (%d/h, %d/jour) et aucun releve en cache"), MaxCallsPerHour, MaxCallsPerDay);
			(*Callback)(MoveTemp(Result));
		}
		return;
	}

	// 4) Vrai appel
	CallLog.Add(Now);
	PendingCallbacks.Add(CacheKey).Emplace(RequestKey, Callback);
	UE_LOG(LogTemp, Log, TEXT("[Weather] Appel OpenWeather %s (%d/%d sur l'heure, %d/%d sur 24 h)"),
		*CacheKey, CallsHour + 1, MaxCallsPerHour, CallLog.Num(), MaxCallsPerDay);

	TSharedRef<IHttpRequest, ESPMode::ThreadSafe> Req = FHttpModule::Get().CreateRequest();
	Req->SetURL(WeatherEndpoint);
	Req->SetVerb(TEXT("GET"));
	Req->SetHeader(TEXT("Content-Type"), TEXT("application/json"));

	ActiveWeatherRequests.Add(CacheKey, Req);

	TWeakObjectPtr<UWeatherSubsystem> WeakThis(this);

	// Rend le resultat a toutes les demandes en attente sur ce point (game thread)
	auto Finish = [WeakThis, CacheKey](FWeatherResult&& Result)
	{
		if (!WeakThis.IsValid()) return;
		if (Result.bSuccess)
		{
			Result.ReceivedUtc = FDateTime::UtcNow();
			WeakThis->WeatherCache.Add(CacheKey, { Result.Data, Result.ReceivedUtc });
		}
		TArray<TPair<FString, TSharedRef<FWeatherCallback, ESPMode::ThreadSafe>>> Waiting;
		WeakThis->PendingCallbacks.RemoveAndCopyValue(CacheKey, Waiting);
		for (TPair<FString, TSharedRef<FWeatherCallback, ESPMode::ThreadSafe>>& Pair : Waiting)
		{
			FWeatherResult Copy = Result;
			Copy.RequestKey = Pair.Key;
			(*Pair.Value)(MoveTemp(Copy));
		}
	};

	Req->OnProcessRequestComplete().BindLambda(
		[WeakThis, CacheKey, Finish](FHttpRequestPtr Request, FHttpResponsePtr Response, bool bWasSuccessful)
		{
			if (!WeakThis.IsValid()) return;

			// cleanup request tracking (souvent callback déjà sur GameThread)
			WeakThis->ActiveWeatherRequests.Remove(CacheKey);

			FWeatherResult Result;
			if (!bWasSuccessful || !Response.IsValid())
			{
				Result.Error = TEXT("HTTP failed or invalid response.");
				Finish(MoveTemp(Result));
				return;
			}

			Result.HttpCode = Response->GetResponseCode();
			const FString JsonString = Response->GetContentAsString();

			UE::Tasks::Launch(UE_SOURCE_LOCATION,
				[Finish, Result = MoveTemp(Result), JsonString]() mutable
				{
					FOpenWeatherResponse Parsed;
					const bool bParsedOk = ConvertWeatherJson(JsonString, Parsed);

					Result.Data = MoveTemp(Parsed);
					Result.bSuccess = bParsedOk && (Result.HttpCode >= 200 && Result.HttpCode < 300);

					if (!bParsedOk)
						Result.Error = TEXT("JSON parse failed.");
					else if (!Result.bSuccess)
						Result.Error = FString::Printf(TEXT("HTTP error code: %d"), Result.HttpCode);

					AsyncTask(ENamedThreads::GameThread,
						[Finish, Result = MoveTemp(Result)]() mutable
						{
							Finish(MoveTemp(Result));
						});
				},
				UE::Tasks::ETaskPriority::BackgroundNormal);
		});

	Req->ProcessRequest();
}

void UWeatherSubsystem::SetRaceSetup(int64 RaceID, FRaceSetup NewRaceSetup)
{
	CurrentRaceSetup = NewRaceSetup;
}
