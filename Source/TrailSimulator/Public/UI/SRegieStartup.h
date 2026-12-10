#pragma once

#include "CoreMinimal.h"
#include "Widgets/SCompoundWidget.h"

class SEditableTextBox;
class STextBlock;

/** Valeurs saisies dans l'écran de démarrage. */
struct FRegieStartupValues
{
	FString RegieId;
	FString Key;
	FString Server;		// IP ou adresse du serveur régie
	FString SRTURL;
};

/**
 * Écran d'attente onSuit affiché au lancement, avant le chargement des courses : régie, clé,
 * serveur régie et sortie SRT du poste. « sauvegarder » mémorise sans lancer, « suis y ! » lance.
 * Maquette Figma « Sans titre », 1920 x 1080, mise à l'échelle de l'écran.
 */
class SRegieStartup : public SCompoundWidget
{
public:
	DECLARE_DELEGATE_OneParam(FOnValues, const FRegieStartupValues&);

	SLATE_BEGIN_ARGS(SRegieStartup) {}
		SLATE_ARGUMENT(FRegieStartupValues, Initial)
		SLATE_EVENT(FOnValues, OnSave)
		SLATE_EVENT(FOnValues, OnLaunch)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);

	/** Champ à focaliser à l'ouverture. */
	TSharedPtr<SWidget> GetFirstField() const;

	void SetMessage(const FText& Message, bool bError = false);

private:
	FRegieStartupValues Read() const;
	TSharedRef<SWidget> MakeField(const FString& Label, const FString& Value, const FText& Hint, TSharedPtr<SEditableTextBox>& OutBox);
	TSharedRef<SWidget> MakeButton(const FString& Label, FOnValues* Target);

	FOnValues OnSave;
	FOnValues OnLaunch;

	TSharedPtr<SEditableTextBox> RegieBox;
	TSharedPtr<SEditableTextBox> KeyBox;
	TSharedPtr<SEditableTextBox> ServerBox;
	TSharedPtr<SEditableTextBox> SRTBox;
	TSharedPtr<STextBlock> MessageText;
};
