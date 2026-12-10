// Copyright LTVProd 2026 All Rights Reserved.

#include "ControlPresetSubsystem.h"
#include "SettingsSubsystem.h"
#include "EnhancedPlayerInput.h"
#include "InputAction.h"
#include "InputCoreTypes.h"
#include "InputMappingContext.h"
#include "HttpModule.h"
#include "Interfaces/IHttpResponse.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"

DEFINE_LOG_CATEGORY_STATIC(LogTrailControls, Log, All);

namespace TrailControls
{
	enum EContext { Moves, Look, Anim, ContextCount };

	static const TCHAR* ContextPaths[ContextCount] = {
		TEXT("/Game/LTVContent/Inputs/IMC_Moves.IMC_Moves"),
		TEXT("/Game/LTVContent/Inputs/IMC_Look.IMC_Look"),
		TEXT("/Game/LTVContent/Inputs/IMC_Animation.IMC_Animation")
	};

	/** Sign : à appliquer pour qu'une valeur positive aille dans le sens du contrat (droite, avant, monter, haut). */
	struct FActionDef { const TCHAR* Name; EContext Context; const TCHAR* Asset; int32 Axis; float Sign; bool bButton; };
	static const FActionDef Actions[] = {
		{ TEXT("move_lateral"),  Moves, TEXT("IA_Moves"), 0,  1.f, false },
		{ TEXT("move_forward"),  Moves, TEXT("IA_Moves"), 1,  1.f, false },
		{ TEXT("move_vertical"), Moves, TEXT("IA_Moves"), 2, -1.f, false },	// Z positif = vers le centre de la Terre
		{ TEXT("look_yaw"),      Look,  TEXT("IA_Look"),  0,  1.f, false },
		{ TEXT("look_pitch"),    Look,  TEXT("IA_Look"),  1, -1.f, false },	// InputPitchScale = -2.5
		{ TEXT("zoom"),          Moves, TEXT("IA_Zoom"),  0,  1.f, false },
		{ TEXT("zoom_reset"),    Moves, TEXT("IA_ResetZoom"),  0, 1.f, true },
		{ TEXT("speed_up"),      Moves, TEXT("IA_SpeedUp"),    0, 1.f, true },
		{ TEXT("speed_down"),    Moves, TEXT("IA_SpeedDown"),  0, 1.f, true },
		{ TEXT("speed_reset"),   Moves, TEXT("IA_ResetSpeed"), 0, 1.f, true },
		{ TEXT("anim_distance"), Anim,  TEXT("IA_AnimFrontBack"), 0, -1.f, false },	// positif = allonge le bras
		{ TEXT("anim_height"),   Anim,  TEXT("IA_AnimUpDown"),    0,  1.f, false },
		{ TEXT("anim_pitch"),    Anim,  TEXT("IA_AnimPitch"),     0,  1.f, false },
		{ TEXT("anim_reset"),    Anim,  TEXT("IA_AnimReset"),     0,  1.f, true },
	};

	/** Digital : touche tout-ou-rien du contrôle, pour les appuis. Paired : autre axe du même stick. */
	struct FControlDef { FKey Key; FKey Digital; FKey Paired; };
	static const TMap<FString, FControlDef>& Controls()
	{
		static const TMap<FString, FControlDef> Defs = []()
		{
			TMap<FString, FControlDef> Map;
			Map.Add(TEXT("left_x"),  { EKeys::Gamepad_LeftX,  EKeys::Invalid, EKeys::Gamepad_LeftY });
			Map.Add(TEXT("left_y"),  { EKeys::Gamepad_LeftY,  EKeys::Invalid, EKeys::Gamepad_LeftX });
			Map.Add(TEXT("right_x"), { EKeys::Gamepad_RightX, EKeys::Invalid, EKeys::Gamepad_RightY });
			Map.Add(TEXT("right_y"), { EKeys::Gamepad_RightY, EKeys::Invalid, EKeys::Gamepad_RightX });
			Map.Add(TEXT("lt"), { EKeys::Gamepad_LeftTriggerAxis,  EKeys::Gamepad_LeftTrigger,  EKeys::Invalid });
			Map.Add(TEXT("rt"), { EKeys::Gamepad_RightTriggerAxis, EKeys::Gamepad_RightTrigger, EKeys::Invalid });
			auto Button = [&Map](const TCHAR* Name, const FKey& Key) { Map.Add(Name, { Key, Key, EKeys::Invalid }); };
			Button(TEXT("lb"), EKeys::Gamepad_LeftShoulder);
			Button(TEXT("rb"), EKeys::Gamepad_RightShoulder);
			Button(TEXT("a"), EKeys::Gamepad_FaceButton_Bottom);
			Button(TEXT("b"), EKeys::Gamepad_FaceButton_Right);
			Button(TEXT("x"), EKeys::Gamepad_FaceButton_Left);
			Button(TEXT("y"), EKeys::Gamepad_FaceButton_Top);
			Button(TEXT("view"), EKeys::Gamepad_Special_Left);
			Button(TEXT("menu"), EKeys::Gamepad_Special_Right);
			Button(TEXT("l3"), EKeys::Gamepad_LeftThumbstick);
			Button(TEXT("r3"), EKeys::Gamepad_RightThumbstick);
			Button(TEXT("dpad_up"), EKeys::Gamepad_DPad_Up);
			Button(TEXT("dpad_down"), EKeys::Gamepad_DPad_Down);
			Button(TEXT("dpad_left"), EKeys::Gamepad_DPad_Left);
			Button(TEXT("dpad_right"), EKeys::Gamepad_DPad_Right);
			return Map;
		}();
		return Defs;
	}

	struct FBinding { const FActionDef* Action; const FControlDef* Control; float Scale; };

	/** Lit "vol" ou "animation" ; contrôle ou action inconnus : ignorés. */
	static void ReadMode(const FJsonObject& Root, const TCHAR* Mode, TArray<FBinding>& Out)
	{
		const TSharedPtr<FJsonObject>* ModeObj = nullptr;
		if (!Root.TryGetObjectField(Mode, ModeObj)) return;
		const bool bAnimMode = !FCString::Strcmp(Mode, TEXT("animation"));
		for (const auto& Pair : (*ModeObj)->Values)
		{
			const FString ControlName(*Pair.Key);
			const TSharedPtr<FJsonObject>* Entry = nullptr;
			if (!Pair.Value.IsValid() || !Pair.Value->TryGetObject(Entry)) continue;
			FString ActionName;
			(*Entry)->TryGetStringField(TEXT("action"), ActionName);
			double Scale = 1.0;
			(*Entry)->TryGetNumberField(TEXT("scale"), Scale);

			FBinding Binding{ nullptr, Controls().Find(ControlName), FMath::Clamp(static_cast<float>(Scale), -3.f, 3.f) };
			for (const FActionDef& Def : Actions)
			{
				if (ActionName == Def.Name && (Def.Context == Anim) == bAnimMode) Binding.Action = &Def;
			}
			if (!Binding.Action || !Binding.Control || (Binding.Action->bButton && !Binding.Control->Digital.IsValid()))
			{
				UE_LOG(LogTrailControls, Warning, TEXT("[Commandes] affectation ignoree : %s.%s -> %s"), Mode, *ControlName, *ActionName);
				continue;
			}
			Out.Add(Binding);
		}
	}
}

FInputActionValue UInputModifierControlPreset::ModifyRaw_Implementation(const UEnhancedPlayerInput* PlayerInput, FInputActionValue CurrentValue, float DeltaTime)
{
	// Zone morte par axe, puis remise à l'échelle 0..1 pour rester continue au seuil
	auto AxisValue = [this](double Value)
	{
		return AxisDeadZone <= 0.f ? Value
			: FMath::Sign(Value) * FMath::Max(0.0, FMath::Abs(Value) - AxisDeadZone) / (1.0 - AxisDeadZone);
	};
	const double Raw = AxisValue(CurrentValue.Get<FVector>().X);
	const FKeyState* Paired = PlayerInput && PairedKey.IsValid() ? PlayerInput->GetKeyState(PairedKey) : nullptr;
	const double Other = Paired ? AxisValue(Paired->RawValue.X) : 0.0;
	const double Size = FMath::Sqrt(Raw * Raw + Other * Other);

	FVector Out = FVector::ZeroVector;
	if (Size > DeadZone)
	{
		const double Amount = FMath::Pow(FMath::Min(1.0, (Size - DeadZone) / (1.0 - DeadZone)), Expo) * FMath::Abs(Scale);
		Out[OutputAxis] = Raw / Size * FMath::Sign(Scale) * (OutputOffset + (1.0 - OutputOffset) * Amount);
	}
	return FInputActionValue(CurrentValue.GetValueType(), Out);
}

void UControlPresetSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	// L'URL de la régie n'est connue qu'une fois le niveau lancé
	PostWorldInitHandle = FWorldDelegates::OnPostWorldInitialization.AddWeakLambda(this,
		[this](UWorld* World, const UWorld::InitializationValues)
		{
			if (!bStartupDone && World && World->IsGameWorld())
			{
				World->OnWorldBeginPlay.AddWeakLambda(this, [this, WeakWorld = TWeakObjectPtr<UWorld>(World)]()
				{
					if (WeakWorld.IsValid() && WeakWorld->GetGameInstance() == GetGameInstance()) RequestCurrentPreset();
				});
			}
		});
}

void UControlPresetSubsystem::Deinitialize()
{
	FWorldDelegates::OnPostWorldInitialization.Remove(PostWorldInitHandle);
	CancelRequest();
	// En PIE les assets restent en mémoire dans l'éditeur : les rendre intacts
	RestoreOriginals();
	Contexts.Reset();
	Super::Deinitialize();
}

void UControlPresetSubsystem::CancelRequest()
{
	if (ActiveRequest.IsValid())
	{
		ActiveRequest->OnProcessRequestComplete().Unbind();
		ActiveRequest->CancelRequest();
		ActiveRequest.Reset();
	}
}

void UControlPresetSubsystem::RequestCurrentPreset()
{
	if (bStartupDone) return;
	bStartupDone = true;
	const USettingsSubsystem* Settings = GetGameInstance()->GetSubsystem<USettingsSubsystem>();
	if (!Settings || Settings->GetMainURL().IsEmpty()) return;

	TSharedRef<IHttpRequest, ESPMode::ThreadSafe> Req = FHttpModule::Get().CreateRequest();
	Req->SetURL(Settings->GetMainURL() + TEXT("commandes/courant"));
	Req->SetVerb(TEXT("GET"));
	Req->SetTimeout(5.f);
	ActiveRequest = Req;
	TWeakObjectPtr<UControlPresetSubsystem> WeakThis(this);
	Req->OnProcessRequestComplete().BindLambda(
		[WeakThis](FHttpRequestPtr, FHttpResponsePtr Response, bool bOk)
		{
			UControlPresetSubsystem* Self = WeakThis.Get();
			if (!Self) return;
			Self->ActiveRequest.Reset();
			if (bOk && Response.IsValid() && EHttpResponseCodes::IsOk(Response->GetResponseCode()))
			{
				Self->ApplyPresetJson(TEXT("courant"), Response->GetContentAsString());
			}
			else
			{
				UE_LOG(LogTrailControls, Log, TEXT("[Commandes] pas de preset sur la regie (code %d), commandes d'origine"),
					Response.IsValid() ? Response->GetResponseCode() : -1);
			}
		});
	if (!Req->ProcessRequest()) ActiveRequest.Reset();
}

bool UControlPresetSubsystem::LoadContexts()
{
	if (Contexts.Num() == TrailControls::ContextCount) return true;
	TArray<FControlPresetContext> Loaded;
	for (const TCHAR* Path : TrailControls::ContextPaths)
	{
		FControlPresetContext& Entry = Loaded.AddDefaulted_GetRef();
		Entry.Context = LoadObject<UInputMappingContext>(nullptr, Path);
		if (!Entry.Context)
		{
			UE_LOG(LogTrailControls, Error, TEXT("[Commandes] contexte introuvable : %s"), Path);
			return false;
		}
		Entry.Original = Entry.Context->GetMappings();
	}
	Contexts = MoveTemp(Loaded);
	return true;
}

void UControlPresetSubsystem::RestoreOriginals()
{
	if (bNative) return;
	for (FControlPresetContext& Entry : Contexts)
	{
		Entry.Context->UnmapAll();
		for (const FEnhancedActionKeyMapping& Mapping : Entry.Original)
		{
			Entry.Context->MapKey(Mapping.Action, Mapping.Key) = Mapping;
		}
	}
	bNative = true;
}

bool UControlPresetSubsystem::ApplySpeedJson(const FString& Json)
{
	TSharedPtr<FJsonObject> Root;
	if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json), Root) || !Root.IsValid() || !ReadSpeed(*Root))
	{
		UE_LOG(LogTrailControls, Warning, TEXT("[Commandes] vitesse : JSON illisible, vitesse inchangee"));
		return false;
	}
	return true;
}

bool UControlPresetSubsystem::ReadSpeed(const FJsonObject& Speed)
{
	FString Mode;
	Speed.TryGetStringField(TEXT("mode"), Mode);
	if (Mode.Equals(TEXT("altitude"), ESearchCase::IgnoreCase))
	{
		FixedSpeed = 0.f;
	}
	else if (Mode.Equals(TEXT("fixe"), ESearchCase::IgnoreCase))
	{
		double Ms = 30.0;
		Speed.TryGetNumberField(TEXT("ms"), Ms);
		FixedSpeed = FMath::Clamp(static_cast<float>(Ms), 1.f, 500.f);
	}
	else
	{
		return false;
	}
	UE_LOG(LogTrailControls, Log, TEXT("[Commandes] vitesse : %s"), FixedSpeed > 0.f ? *FString::Printf(TEXT("fixe %.0f m/s"), FixedSpeed) : TEXT("selon l'altitude"));
	return true;
}

bool UControlPresetSubsystem::ApplyPresetJson(const FString& PresetName, const FString& Json)
{
	using namespace TrailControls;

	TSharedPtr<FJsonObject> Root;
	if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json), Root) || !Root.IsValid())
	{
		UE_LOG(LogTrailControls, Warning, TEXT("[Commandes] %s : JSON illisible, commandes inchangees"), *PresetName);
		return false;
	}

	// Réglage de vitesse commun, joint par la régie à n'importe quel preset (natif compris)
	const TSharedPtr<FJsonObject>* Speed = nullptr;
	if (Root->TryGetObjectField(TEXT("vitesse"), Speed))
	{
		ReadSpeed(**Speed);
	}

	bool bWantNative = false;
	Root->TryGetBoolField(TEXT("native"), bWantNative);
	if (bWantNative)
	{
		CancelRequest();
		bStartupDone = true;
		RestoreOriginals();
		UE_LOG(LogTrailControls, Log, TEXT("[Commandes] %s : commandes d'origine"), *PresetName);
		return true;
	}

	// Tout est lu avant de toucher aux affectations en cours
	TArray<FBinding> Bindings;
	ReadMode(*Root, TEXT("vol"), Bindings);
	ReadMode(*Root, TEXT("animation"), Bindings);
	if (Bindings.IsEmpty() || !LoadContexts())
	{
		UE_LOG(LogTrailControls, Warning, TEXT("[Commandes] %s : aucune affectation utilisable, commandes inchangees"), *PresetName);
		return false;
	}

	double DeadZone = 0.1, AxisDeadZone = 0.0, Expo = 1.0;
	const TSharedPtr<FJsonObject>* Sticks = nullptr;
	if (Root->TryGetObjectField(TEXT("sticks"), Sticks))
	{
		(*Sticks)->TryGetNumberField(TEXT("deadzone"), DeadZone);
		(*Sticks)->TryGetNumberField(TEXT("expo"), Expo);
		(*Sticks)->TryGetNumberField(TEXT("axis_deadzone"), AxisDeadZone);
	}

	// Une réponse de démarrage encore attendue ne doit pas écraser ce choix
	CancelRequest();
	bStartupDone = true;
	bNative = false;

	for (FControlPresetContext& Entry : Contexts)
	{
		Entry.Context->UnmapAll();
		for (const FEnhancedActionKeyMapping& Mapping : Entry.Original)
		{
			// Clavier et souris : toujours gardés tels quels
			if (!Mapping.Key.IsGamepadKey()) Entry.Context->MapKey(Mapping.Action, Mapping.Key) = Mapping;
		}
	}

	for (const FBinding& Binding : Bindings)
	{
		const FActionDef& Def = *Binding.Action;
		FControlPresetContext& Entry = Contexts[Def.Context];
		const FEnhancedActionKeyMapping* Source = Entry.Original.FindByPredicate(
			[&Def](const FEnhancedActionKeyMapping& Mapping) { return Mapping.Action && Mapping.Action->GetName() == Def.Asset; });
		if (!Source) continue;

		FEnhancedActionKeyMapping& Mapping = Entry.Context->MapKey(Source->Action, Def.bButton ? Binding.Control->Digital : Binding.Control->Key);
		if (Def.bButton) continue;

		const bool bStick = Binding.Control->Paired.IsValid();
		UInputModifierControlPreset* Modifier = NewObject<UInputModifierControlPreset>(Entry.Context, NAME_None, RF_Transient);
		Modifier->Scale = Binding.Scale * Def.Sign;
		Modifier->OutputAxis = Def.Axis;
		Modifier->PairedKey = Binding.Control->Paired;
		Modifier->DeadZone = bStick ? FMath::Clamp(static_cast<float>(DeadZone), 0.f, 0.5f) : 0.f;
		Modifier->AxisDeadZone = bStick ? FMath::Clamp(static_cast<float>(AxisDeadZone), 0.f, 0.5f) : 0.f;
		Modifier->Expo = bStick ? FMath::Clamp(static_cast<float>(Expo), 1.f, 3.f) : 1.f;
		// IA_Moves porte sa propre zone morte (0.2), commune au clavier : compensée ici
		Modifier->OutputOffset = FCString::Strcmp(Def.Asset, TEXT("IA_Moves")) == 0 ? 0.2f : 0.f;
		Mapping.Modifiers.Add(Modifier);
		if (Def.Context == Look)
		{
			Mapping.Modifiers.Add(NewObject<UInputModifierSmooth>(Entry.Context, NAME_None, RF_Transient));	// comme l'origine
		}
	}
	UE_LOG(LogTrailControls, Log, TEXT("[Commandes] %s applique : %d affectations"), *PresetName, Bindings.Num());
	return true;
}
