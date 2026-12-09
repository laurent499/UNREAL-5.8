// Copyright LTVProd 2026 All Rights Reserved.

#include "RegieLinkSubsystem.h"

#include "HttpModule.h"
#include "Interfaces/IHttpResponse.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "Misc/CommandLine.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/Parse.h"
#include "HAL/PlatformTime.h"
#include "Misc/App.h"
#include "Engine/GameInstance.h"
#include "SettingsSubsystem.h"
#include "SlateNotificationsBFL.h"

DEFINE_LOG_CATEGORY_STATIC(LogRegieLink, Log, All);

namespace RegieLink
{
	static const TCHAR* Section = TEXT("RegieLink");

	static bool IsValidId(const FString& Id)
	{
		if (Id.IsEmpty() || Id.Len() > 32) return false;
		for (const TCHAR C : Id)
		{
			if (!FChar::IsAlnum(C) && C != TEXT('-') && C != TEXT('_')) return false;
		}
		return true;
	}

	static FString TrimServer(FString Server)
	{
		Server.TrimStartAndEndInline();
		while (Server.EndsWith(TEXT("/"))) Server.LeftChopInline(1);
		return Server;
	}
}

bool URegieLinkSubsystem::SplitMainURL(const FString& MainURL, FString& OutServer, FString& OutRegie)
{
	// http://hote:5050/regie/2/  ->  http://hote:5050 + 2
	const int32 At = MainURL.Find(TEXT("/regie/"), ESearchCase::IgnoreCase, ESearchDir::FromEnd);
	if (At == INDEX_NONE) return false;
	OutServer = RegieLink::TrimServer(MainURL.Left(At));
	FString Rest = MainURL.Mid(At + 7);
	int32 Slash;
	if (Rest.FindChar(TEXT('/'), Slash)) Rest.LeftInline(Slash);
	OutRegie = Rest;
	return !OutServer.IsEmpty() && RegieLink::IsValidId(OutRegie);
}

URegieLinkSubsystem::FRegieConfig URegieLinkSubsystem::ResolveConfig(const FString& MainURL)
{
	FRegieConfig Config;
	const TCHAR* Cmd = FCommandLine::Get();
	FString Value;
	bool bFromCommandLine = false;

	if (FParse::Value(Cmd, TEXT("Regie="), Value) && RegieLink::IsValidId(Value)) { Config.RegieId = Value; bFromCommandLine = true; }
	if (FParse::Value(Cmd, TEXT("RegieKey="), Value) && !Value.IsEmpty()) { Config.Key = Value; bFromCommandLine = true; }
	if (FParse::Value(Cmd, TEXT("RegieServer="), Value) && !Value.IsEmpty()) { Config.Server = RegieLink::TrimServer(Value); bFromCommandLine = true; }

	if (GConfig)
	{
		// Valeurs de la ligne de commande mémorisées : un simple relancement garde sa régie
		if (bFromCommandLine)
		{
			if (!Config.RegieId.IsEmpty()) GConfig->SetString(RegieLink::Section, TEXT("Regie"), *Config.RegieId, GGameUserSettingsIni);
			if (!Config.Key.IsEmpty()) GConfig->SetString(RegieLink::Section, TEXT("Key"), *Config.Key, GGameUserSettingsIni);
			if (!Config.Server.IsEmpty()) GConfig->SetString(RegieLink::Section, TEXT("Server"), *Config.Server, GGameUserSettingsIni);
			GConfig->Flush(false, GGameUserSettingsIni);
		}
		if (Config.RegieId.IsEmpty() && GConfig->GetString(RegieLink::Section, TEXT("Regie"), Value, GGameUserSettingsIni) && RegieLink::IsValidId(Value)) Config.RegieId = Value;
		if (Config.Key.IsEmpty() && GConfig->GetString(RegieLink::Section, TEXT("Key"), Value, GGameUserSettingsIni)) Config.Key = Value;
		if (Config.Server.IsEmpty() && GConfig->GetString(RegieLink::Section, TEXT("Server"), Value, GGameUserSettingsIni)) Config.Server = RegieLink::TrimServer(Value);
	}

	// Repli : l'URL principale du .sav (…/regie/2/) donne serveur et régie
	FString UrlServer, UrlRegie;
	if (SplitMainURL(MainURL, UrlServer, UrlRegie))
	{
		if (Config.Server.IsEmpty()) Config.Server = UrlServer;
		if (Config.RegieId.IsEmpty()) Config.RegieId = UrlRegie;
	}
	return Config;
}

bool URegieLinkSubsystem::OverrideMainURL(FString& InOutMainURL)
{
	// Seule une régie choisie au lancement (ligne de commande ou ini) remplace l'URL du .sav
	const FRegieConfig Config = ResolveConfig(InOutMainURL);
	FString UrlServer, UrlRegie;
	const bool bParsed = SplitMainURL(InOutMainURL, UrlServer, UrlRegie);
	if (Config.RegieId.IsEmpty() || Config.Server.IsEmpty()) return false;
	if (bParsed && UrlServer == Config.Server && UrlRegie == Config.RegieId) return false;

	const FString NewURL = FString::Printf(TEXT("%s/regie/%s/"), *Config.Server, *Config.RegieId);
	UE_LOG(LogRegieLink, Log, TEXT("[Regie] URL principale %s -> %s"), *InOutMainURL, *NewURL);
	InOutMainURL = NewURL;
	return true;
}

void URegieLinkSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);

	const FRegieConfig Config = ResolveConfig(FString());
	RegieId = Config.RegieId;
	Key = Config.Key;
	Server = Config.Server;

	const TCHAR* Cmd = FCommandLine::Get();
	int32 Port = 0;
	if (FParse::Value(Cmd, TEXT("CommandPort="), Port) && Port > 0 && Port < 65536) CommandPort = Port;
	if (FParse::Value(Cmd, TEXT("RCPort="), Port) && Port > 0 && Port < 65536) RCPort = Port;

	// La clé est l'accord explicite : sans elle, aucun envoi (poste comme avant)
	if (Key.IsEmpty())
	{
		UE_LOG(LogRegieLink, Log, TEXT("[Regie] pas de cle de regie (-RegieKey=) : pas d'annonce"));
		return;
	}

	UE_LOG(LogRegieLink, Log, TEXT("[Regie] annonce de la regie '%s' a '%s' toutes les %.0f s"), *RegieId, *Server, HelloIntervalSeconds);
	SendHello();
	TickerHandle = FTSTicker::GetCoreTicker().AddTicker(
		FTickerDelegate::CreateUObject(this, &URegieLinkSubsystem::Tick), HelloIntervalSeconds);
}

void URegieLinkSubsystem::Deinitialize()
{
	if (TickerHandle.IsValid())
	{
		FTSTicker::GetCoreTicker().RemoveTicker(TickerHandle);
		TickerHandle.Reset();
	}
	CancelRequest();
	Super::Deinitialize();
}

bool URegieLinkSubsystem::IsLinked() const
{
	return LastAcceptedTime > 0.0 && FPlatformTime::Seconds() - LastAcceptedTime < LinkedTimeoutSeconds;
}

bool URegieLinkSubsystem::Tick(float /*DeltaTime*/)
{
	SendHello();
	return true;
}

void URegieLinkSubsystem::CancelRequest()
{
	if (ActiveRequest.IsValid())
	{
		ActiveRequest->OnProcessRequestComplete().Unbind();
		ActiveRequest->CancelRequest();
		ActiveRequest.Reset();
	}
}

void URegieLinkSubsystem::SendHello()
{
	if (ActiveRequest.IsValid()) return;	// annonce précédente encore en cours

	// Régie ou serveur absents au lancement : repris de l'URL principale, connue une fois le .sav lu
	if (RegieId.IsEmpty() || Server.IsEmpty())
	{
		const UGameInstance* GI = GetGameInstance();
		const USettingsSubsystem* Settings = GI ? GI->GetSubsystem<USettingsSubsystem>() : nullptr;
		FString UrlServer, UrlRegie;
		if (Settings && SplitMainURL(Settings->GetMainURL(), UrlServer, UrlRegie))
		{
			if (Server.IsEmpty()) Server = UrlServer;
			if (RegieId.IsEmpty()) RegieId = UrlRegie;
		}
		if (RegieId.IsEmpty() || Server.IsEmpty()) return;
	}

	FString Body;
	const TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&Body);
	Writer->WriteObjectStart();
	Writer->WriteValue(TEXT("cle"), Key);
	Writer->WriteValue(TEXT("portCommandes"), CommandPort);
	Writer->WriteValue(TEXT("portRC"), RCPort);
	Writer->WriteValue(TEXT("version"), FString(FApp::GetBuildVersion()));
	Writer->WriteObjectEnd();
	Writer->Close();

	TSharedRef<IHttpRequest, ESPMode::ThreadSafe> Req = FHttpModule::Get().CreateRequest();
	Req->SetURL(FString::Printf(TEXT("%s/regie/%s/hello"), *Server, *RegieId));
	Req->SetVerb(TEXT("POST"));
	Req->SetHeader(TEXT("Content-Type"), TEXT("application/json"));
	Req->SetContentAsString(Body);
	Req->SetTimeout(5.f);
	ActiveRequest = Req;

	TWeakObjectPtr<URegieLinkSubsystem> WeakThis(this);
	Req->OnProcessRequestComplete().BindLambda(
		[WeakThis](FHttpRequestPtr, FHttpResponsePtr Response, bool bOk)
		{
			URegieLinkSubsystem* Self = WeakThis.Get();
			if (!Self) return;
			Self->ActiveRequest.Reset();

			const int32 Code = Response.IsValid() ? Response->GetResponseCode() : -1;
			if (bOk && Response.IsValid() && EHttpResponseCodes::IsOk(Code))
			{
				TSharedPtr<FJsonObject> Json;
				const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Response->GetContentAsString());
				if (FJsonSerializer::Deserialize(Reader, Json) && Json.IsValid())
				{
					Json->TryGetStringField(TEXT("nom"), Self->RegieName);
					Json->TryGetStringField(TEXT("srt"), Self->RegieSRT);
				}
				if (Self->LastErrorCode != 0 || Self->LastAcceptedTime <= 0.0)
				{
					UE_LOG(LogRegieLink, Log, TEXT("[Regie] annonce acceptee : %s"), *Self->RegieName);
					USlateNotificationsBFL::SlateNotify(FText::FromString(
						FString::Printf(TEXT("Poste relie a %s"), *Self->RegieName)), EMessageType::Success);
				}
				Self->LastAcceptedTime = FPlatformTime::Seconds();
				Self->LastErrorCode = 0;
				return;
			}

			// Même erreur répétée toutes les 10 s : signalée une seule fois
			if (Code == Self->LastErrorCode) return;
			Self->LastErrorCode = Code;
			FString Reason = Response.IsValid() ? Response->GetContentAsString().Left(200) : TEXT("serveur injoignable");
			if (Code == 401) Reason = TEXT("cle de regie fausse : relancer avec la ligne de la page Regies");
			else if (Code == 403) Reason = TEXT("annonce refusee hors reseau local");
			else if (Code == 404) Reason = TEXT("regie inconnue du serveur : la creer dans la page Regies");
			UE_LOG(LogRegieLink, Warning, TEXT("[Regie] annonce de la regie %s refusee (%d) : %s"), *Self->RegieId, Code, *Reason);
			USlateNotificationsBFL::SlateNotify(FText::FromString(
				FString::Printf(TEXT("Regie %s : %s"), *Self->RegieId, *Reason)), EMessageType::Error);
		});
	if (!Req->ProcessRequest()) ActiveRequest.Reset();
}
