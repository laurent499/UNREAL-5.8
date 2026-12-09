// Copyright LTVProd 2026 All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "TrailTemplateTypes.generated.h"

/**
 * @brief Template graphique d'une course, lu sur la régie (GET template/<nom>).
 * @note Les couleurs arrivent en hexa sRGB (#RRGGBBAA), déjà résolues par la régie,
 *       sauf "race" qui désigne la couleur de la course et se résout ici.
 *       Les noms des champs suivent le JSON (la correspondance ignore la casse).
 */
USTRUCT(BlueprintType)
struct SHAREDTYPES_API FTrailTemplateGlobals
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly) FString Primary = TEXT("#000000FF");
	UPROPERTY(BlueprintReadOnly) FString Secondary = TEXT("race");
	UPROPERTY(BlueprintReadOnly) FString Accent = TEXT("race");
	UPROPERTY(BlueprintReadOnly) FString TextLight = TEXT("#FFFFFFFF");
	UPROPERTY(BlueprintReadOnly) FString TextDark = TEXT("#000000FF");
	/** 0 = angles vifs, 1 = arrondi maximal. */
	UPROPERTY(BlueprintReadOnly) float CornerRadius = 0.f;
	/** Biseau des fonds, en degrés. */
	UPROPERTY(BlueprintReadOnly) float Slant = 0.f;
	/** Dossier des pictos : /Game/LTVContent/2D/Pictos/<PictoSet>. */
	UPROPERTY(BlueprintReadOnly) FString PictoSet = TEXT("Generic");
};

/** Couleurs d'un empilement checkpoint ou POI, de haut en bas. */
USTRUCT(BlueprintType)
struct SHAREDTYPES_API FTrailTemplateStack
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly) FString Foot = TEXT("race");
	UPROPERTY(BlueprintReadOnly) FString MainPicto = TEXT("#FFFFFFFF");
	UPROPERTY(BlueprintReadOnly) FString NameBkg = TEXT("#000000FF");
	UPROPERTY(BlueprintReadOnly) FString NameBorder = TEXT("race");
	UPROPERTY(BlueprintReadOnly) FString NameText = TEXT("#FFFFFFFF");
	UPROPERTY(BlueprintReadOnly) FString InfosBkg = TEXT("race");
	UPROPERTY(BlueprintReadOnly) FString InfosText = TEXT("#000000FF");
	UPROPERTY(BlueprintReadOnly) FString InfosPicto = TEXT("#000000FF");
	UPROPERTY(BlueprintReadOnly) FString Line1 = TEXT("#000000FF");
	UPROPERTY(BlueprintReadOnly) FString WeatherBkg = TEXT("race");
	UPROPERTY(BlueprintReadOnly) FString WeatherText = TEXT("#000000FF");
	UPROPERTY(BlueprintReadOnly) FString Line2 = TEXT("race");
};

/** Cartouche des coureurs. */
USTRUCT(BlueprintType)
struct SHAREDTYPES_API FTrailTemplateRunner
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly) FString Foot = TEXT("race");
	UPROPERTY(BlueprintReadOnly) FString NameBkg = TEXT("#FFFFFFFF");
	UPROPERTY(BlueprintReadOnly) FString NameText = TEXT("#FFFFFFFF");
	UPROPERTY(BlueprintReadOnly) FString ClubBkg = TEXT("#000000FF");
	UPROPERTY(BlueprintReadOnly) FString ClubText = TEXT("#FFFFFFFF");
	UPROPERTY(BlueprintReadOnly) FString Slash = TEXT("#98BF16FF");
	/** Éléments présents dans le design ; l'opérateur peut toujours les masquer. */
	UPROPERTY(BlueprintReadOnly) bool ShowPhoto = true;
	UPROPERTY(BlueprintReadOnly) bool ShowClub = true;
	UPROPERTY(BlueprintReadOnly) bool ShowFlag = true;
	UPROPERTY(BlueprintReadOnly) float BkgLeftMargin = 250.f;
	UPROPERTY(BlueprintReadOnly) float BkgRightMargin = 50.f;
	/** Hauteur du cartouche au-dessus du coureur (VDelta). */
	UPROPERTY(BlueprintReadOnly) float Height = 100.f;
	/** Photo : "left" (dans la marge gauche des fonds, d'origine) ou "above" (posée sur la barre du nom). */
	UPROPERTY(BlueprintReadOnly) FString PhotoPosition = TEXT("left");
	/** Photo au-dessus : décalage horizontal en cm (positif vers la droite) après l'alignement sur le drapeau ou le nom. */
	UPROPERTY(BlueprintReadOnly) float PhotoOffset = 0.f;
	/** Drapeau : "club" (dans la barre du club, d'origine) ou "name" (dans la barre du nom, avant le nom). */
	UPROPERTY(BlueprintReadOnly) FString FlagPosition = TEXT("club");
	/** Dégradé gauche -> droite sur le fond du nom, de NameGradientFrom à NameGradientTo (sinon NameBkg uni). */
	UPROPERTY(BlueprintReadOnly) bool NameGradient = false;
	UPROPERTY(BlueprintReadOnly) FString NameGradientFrom = TEXT("#000000FF");
	UPROPERTY(BlueprintReadOnly) FString NameGradientTo = TEXT("race");
};

/** Rendu du tracé lumineux de la course. */
USTRUCT(BlueprintType)
struct SHAREDTYPES_API FTrailTemplateTrail
{
	GENERATED_BODY()

	/** "classic" = matériaux d'origine du tube, "tube" = tube plein sans disques aux jonctions, "filament" = brins tressés. */
	UPROPERTY(BlueprintReadOnly) FString Style = TEXT("classic");
	/** Largeur d'un brin (part du demi-tour du tube). */
	UPROPERTY(BlueprintReadOnly) float StrandWidth = 0.035f;
	/** Longueur d'onde de la tresse, en mètres. */
	UPROPERTY(BlueprintReadOnly) float StrandWave = 260.f;
	/** Vitesse de la vague qui court le long du tracé (0 = figée). */
	UPROPERTY(BlueprintReadOnly) float StrandSpeed = 0.8f;
	/** Éclat des brins. */
	UPROPERTY(BlueprintReadOnly) float StrandGain = 1.6f;
	/** Éclat du cœur glow sous les brins. */
	UPROPERTY(BlueprintReadOnly) float Core = 0.8f;
	/** Largeur minimale du tracé à l'écran, en pixels (tube et filaments). */
	UPROPERTY(BlueprintReadOnly) float MinPx = 14.f;
};

/** Bornes kilométriques (« 14 Km ») : fond derrière la distance pour la lire sur le terrain. */
USTRUCT(BlueprintType)
struct SHAREDTYPES_API FTrailTemplateKm
{
	GENERATED_BODY()

	/** Fond derrière la distance ; alpha 0 = pas de fond. */
	UPROPERTY(BlueprintReadOnly) FString Bkg = TEXT("#000000CC");
	UPROPERTY(BlueprintReadOnly) FString Text = TEXT("race");
	/** Forme des angles : "globals" (comme les autres fonds), "square", "rounded" ou "slant". */
	UPROPERTY(BlueprintReadOnly) FString Shape = TEXT("rounded");
	/** Arrondi quand Shape = "rounded" (part de la hauteur du fond, 0,5 = pilule). */
	UPROPERTY(BlueprintReadOnly) float CornerRadius = 0.3f;
	/** Biseau en degrés quand Shape = "slant" (positif : le haut penche à droite). */
	UPROPERTY(BlueprintReadOnly) float Slant = 12.f;
	/** Marge autour du texte, en part de sa hauteur. */
	UPROPERTY(BlueprintReadOnly) float Padding = 0.2f;
};

/** Cartouche du nom des segments du tracé : forme et hauteur (ses couleurs se règlent par segment dans la régie). */
USTRUCT(BlueprintType)
struct SHAREDTYPES_API FTrailTemplateSegment
{
	GENERATED_BODY()

	/** Forme des angles : "globals" (comme les autres fonds), "square", "rounded" ou "slant". */
	UPROPERTY(BlueprintReadOnly) FString Shape = TEXT("square");
	/** Arrondi quand Shape = "rounded" (part de la hauteur du fond, 0,5 = pilule). */
	UPROPERTY(BlueprintReadOnly) float CornerRadius = 0.3f;
	/** Biseau en degrés quand Shape = "slant" (positif : le haut penche à droite). */
	UPROPERTY(BlueprintReadOnly) float Slant = 12.f;
	/** Marge autour du texte, en part de sa hauteur. */
	UPROPERTY(BlueprintReadOnly) float Padding = 0.2f;
	/** Hauteur du bas du cartouche au-dessus du sol (m), sauf hauteur propre au segment. */
	UPROPERTY(BlueprintReadOnly) float Height = 45.f;
	/** Taille selon la distance à la caméra, comme les checkpoints (même proche / loin et même min / max de la course). */
	UPROPERTY(BlueprintReadOnly) bool AutoScale = true;
};

USTRUCT(BlueprintType)
struct SHAREDTYPES_API FTrailTemplate
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly) FString Name;
	/** Mise en page prédéfinie : famille de classes Generic, GTWS, UTMB ou Nike. */
	UPROPERTY(BlueprintReadOnly) FString Base = TEXT("Generic");
	UPROPERTY(BlueprintReadOnly) FTrailTemplateGlobals Globals;
	UPROPERTY(BlueprintReadOnly) FTrailTemplateStack Checkpoint;
	UPROPERTY(BlueprintReadOnly) FTrailTemplateStack Poi;
	UPROPERTY(BlueprintReadOnly) FTrailTemplateRunner Runner;
	UPROPERTY(BlueprintReadOnly) FTrailTemplateKm Km;
	UPROPERTY(BlueprintReadOnly) FTrailTemplateSegment Segment;
	UPROPERTY(BlueprintReadOnly) FTrailTemplateTrail Trail;

	/**
	 * @brief Lit une couleur du template en sRGB (pour les TextRender).
	 * @param Value Hexa sRGB (#RRGGBBAA), ou "race" pour la couleur de la course, suivi d'une
	 *        opacité facultative en pourcents qui multiplie l'alpha ("race@80"). La régie résout
	 *        déjà l'opacité des hexa : en pratique seul "race@NN" arrive avec un suffixe.
	 * @param RaceColor Couleur de la course, en hexa sRGB.
	 */
	static FColor ToSRGB(const FString& Value, const FString& RaceColor)
	{
		FString Color = Value;
		FString Percent;
		float Opacity = 1.f;
		if (Value.Split(TEXT("@"), &Color, &Percent))
		{
			Opacity = FMath::Clamp(FCString::Atof(*Percent) / 100.f, 0.f, 1.f);
		}
		Color.TrimStartAndEndInline();
		FColor Out = FColor::FromHex(Color.Equals(TEXT("race"), ESearchCase::IgnoreCase) ? RaceColor : Color);
		Out.A = static_cast<uint8>(FMath::RoundToInt(Out.A * Opacity));
		return Out;
	}

	/** Même lecture, en linéaire. L'alpha est l'opacité (0 à 1), voir RoundedPanel::ApplyBkgOpacity. */
	static FLinearColor ToLinear(const FString& Value, const FString& RaceColor)
	{
		return FLinearColor::FromSRGBColor(ToSRGB(Value, RaceColor));
	}
};
