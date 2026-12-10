// Copyright LTVProd 2026 All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "ControlPresetSubsystem.h"
#include "EnhancedPlayerInput.h"
#include "Engine/GameInstance.h"
#include "InputAction.h"
#include "InputCoreTypes.h"
#include "InputMappingContext.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FControlPresetTest, "TrailSimulator.ControlPreset",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FControlPresetTest::RunTest(const FString&)
{
	TArray<UInputMappingContext*> Contexts;
	TArray<TArray<FEnhancedActionKeyMapping>> Before;
	for (const TCHAR* Name : { TEXT("IMC_Moves"), TEXT("IMC_Look"), TEXT("IMC_Animation") })
	{
		UInputMappingContext* Context = LoadObject<UInputMappingContext>(nullptr, *FString::Printf(TEXT("/Game/LTVContent/Inputs/%s.%s"), Name, Name));
		if (!TestNotNull(Name, Context)) return false;
		Contexts.Add(Context);
		Before.Add(Context->GetMappings());
	}
	// Mêmes touches, actions et objets modificateurs, dans le même ordre
	auto CheckOriginal = [&](const TCHAR* When)
	{
		for (int32 c = 0; c < Contexts.Num(); ++c)
		{
			const TArray<FEnhancedActionKeyMapping>& Now = Contexts[c]->GetMappings();
			if (!TestEqual(When, Now.Num(), Before[c].Num())) continue;
			for (int32 i = 0; i < Now.Num(); ++i)
			{
				TestTrue(When, Now[i].Key == Before[c][i].Key && Now[i].Action == Before[c][i].Action
					&& Now[i].Modifiers == Before[c][i].Modifiers && Now[i].Triggers == Before[c][i].Triggers);
			}
		}
	};

	UControlPresetSubsystem* Presets = NewObject<UControlPresetSubsystem>(NewObject<UGameInstance>(GEngine));
	TestTrue(TEXT("natif accepte"), Presets->ApplyPresetJson(TEXT("actuel"), TEXT(R"({"native":true,"vol":{"a":{"action":"zoom"}}})")));
	CheckOriginal(TEXT("natif : rien ne change"));
	AddExpectedError(TEXT("Commandes"), EAutomationExpectedErrorFlags::Contains, 0);
	TestFalse(TEXT("JSON illisible refuse"), Presets->ApplyPresetJson(TEXT("x"), TEXT("pas du json")));
	CheckOriginal(TEXT("JSON illisible : rien ne change"));

	TestTrue(TEXT("preset applique"), Presets->ApplyPresetJson(TEXT("drone_rc"), TEXT(R"({"native":false,"sticks":{"deadzone":0.1,"expo":1},
		"vol":{"left_y":{"action":"move_vertical","scale":1},"rt":{"action":"look_pitch","scale":0.5},"left_x":{"action":"speed_up"},"zz":{"action":"zoom"}},
		"animation":{"b":{"action":"anim_reset"}}})")));
	TestFalse(TEXT("non natif"), Presets->IsNative());

	int32 Keyboard = 0, KeyboardBefore = 0, Pad = 0;
	for (int32 c = 0; c < Contexts.Num(); ++c)
	{
		for (const FEnhancedActionKeyMapping& M : Before[c]) if (!M.Key.IsGamepadKey()) ++KeyboardBefore;
		for (const FEnhancedActionKeyMapping& M : Contexts[c]->GetMappings()) { if (M.Key.IsGamepadKey()) ++Pad; else ++Keyboard; }
	}
	TestEqual(TEXT("clavier et souris gardes"), Keyboard, KeyboardBefore);
	TestEqual(TEXT("affectations manette"), Pad, 3);	// stick sur un appui et controle inconnu ignores

	const FEnhancedActionKeyMapping* Vertical = Contexts[0]->GetMappings().FindByPredicate(
		[](const FEnhancedActionKeyMapping& M) { return M.Key == EKeys::Gamepad_LeftY; });
	if (TestNotNull(TEXT("stick gauche vertical"), Vertical) && TestEqual(TEXT("un modificateur"), Vertical->Modifiers.Num(), 1))
	{
		const UEnhancedPlayerInput* Input = GetDefault<UEnhancedPlayerInput>();
		// Comme Enhanced Input à l'activation des affectations : le modificateur est dupliqué
		const UInputModifier* Active = DuplicateObject<UInputModifier>(Vertical->Modifiers[0], nullptr);
		auto Eval = [&](float Raw)
		{
			return Active->ModifyRaw(Input, FInputActionValue(EInputActionValueType::Axis3D, FVector(Raw, 0, 0)), 0.04f).Get<FVector>();
		};
		TestEqual(TEXT("plein haut = monter (Z negatif)"), Eval(1.f), FVector(0, 0, -1));
		TestEqual(TEXT("plein bas"), Eval(-1.f), FVector(0, 0, 1));
		TestEqual(TEXT("zone morte"), Eval(0.05f), FVector::ZeroVector);
		UInputModifierControlPreset* Axial = CastChecked<UInputModifierControlPreset>(DuplicateObject<UInputModifier>(Active, nullptr));
		Axial->AxisDeadZone = 0.2f;
		const FVector Edge = Axial->ModifyRaw(Input, FInputActionValue(EInputActionValueType::Axis3D, FVector(0.15f, 0, 0)), 0.04f).Get<FVector>();
		TestEqual(TEXT("zone morte par axe"), Edge, FVector::ZeroVector);
		const FVector Full = Axial->ModifyRaw(Input, FInputActionValue(EInputActionValueType::Axis3D, FVector(1.f, 0, 0)), 0.04f).Get<FVector>();
		TestEqual(TEXT("zone morte par axe : plein stick"), Full, FVector(0, 0, -1));
	}

	Presets->ApplyPresetJson(TEXT("actuel"), TEXT(R"({"native":true})"));
	TestTrue(TEXT("natif"), Presets->IsNative());
	CheckOriginal(TEXT("retour au natif"));
	return true;
}

#endif
