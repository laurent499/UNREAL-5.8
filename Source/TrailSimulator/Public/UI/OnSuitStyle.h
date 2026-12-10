#pragma once

#include "CoreMinimal.h"
#include "Fonts/SlateFontInfo.h"
#include "Styling/SlateBrush.h"
#include "Styling/SlateTypes.h"

/**
 * Charte des écrans onSuit (maquette Figma « écran d'attente ») : écran de démarrage de la régie
 * et écran de chargement. Fond #191919, filets jaunes #D4B432, champs et boutons arrondis
 * (rayon 20) cerclés de blanc, texte Consolas.
 * Images : Content/Slate/OnSuit (titre onSuit, logo LTV PROD), copiées telles quelles au packaging.
 */
namespace OnSuitStyle
{
	// Couleurs lineaires (sRGB de la maquette en commentaire) : constexpr, utilisables dans des constantes d'autres fichiers
	inline constexpr FLinearColor Background(0.0097f, 0.0097f, 0.0097f, 1.f);	// #191919
	inline constexpr FLinearColor Title(0.8963f, 0.8963f, 0.8963f, 1.f);	// #F3F3F3
	inline constexpr FLinearColor Text(1.f, 1.f, 1.f, 1.f);
	inline constexpr FLinearColor Muted(0.3813f, 0.3813f, 0.3813f, 1.f);	// #A6A6A6
	inline constexpr FLinearColor Accent(0.6584f, 0.4564f, 0.0319f, 1.f);	// #D4B432
	inline constexpr FLinearColor Ok(0.1070f, 0.5841f, 0.1981f, 1.f);	// #5CC97B
	inline constexpr FLinearColor Run = Accent;
	inline constexpr FLinearColor Fail(0.8632f, 0.0887f, 0.0887f, 1.f);	// #EF5454

	/** Consolas du système (texte de la maquette), sinon la police par défaut. Taille en points Slate. */
	FSlateFontInfo Font(float Size, bool bBold = false);

	/** Même police, taille en px de la maquette Figma (convertie en points Slate). */
	FSlateFontInfo FontPx(float Px, bool bBold = false);

	/** Rectangle arrondi (brosse conservée en cache). */
	const FSlateBrush* Rounded(const FLinearColor& Fill, float Radius, const FLinearColor& Outline = FLinearColor::Transparent, float OutlineWidth = 0.f);

	/** Champ de saisie : fond transparent, texte blanc ; le cadre arrondi est dessiné autour. */
	const FEditableTextBoxStyle& TextBoxStyle(float FontSize);

	/** Bouton cerclé de blanc, léger fond au survol et à l'appui. */
	const FButtonStyle& ButtonStyle();

	/** Image de Content/Slate/OnSuit, ou nullptr si le fichier manque. */
	const FSlateBrush* Image(const TCHAR* FileName, const FVector2D& Size);
}
