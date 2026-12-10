#include "UI/OnSuitStyle.h"

#include "Brushes/SlateImageBrush.h"
#include "Brushes/SlateNoResource.h"
#include "Brushes/SlateRoundedBoxBrush.h"
#include "HAL/FileManager.h"
#include "Misc/Paths.h"
#include "Styling/CoreStyle.h"

namespace OnSuitStyle
{
	static const FString& ConsolasPath(bool bBold)
	{
		static const FString Regular = FPaths::Combine(FPlatformMisc::GetEnvironmentVariable(TEXT("WINDIR")), TEXT("Fonts"), TEXT("consola.ttf"));
		static const FString Bold = FPaths::Combine(FPlatformMisc::GetEnvironmentVariable(TEXT("WINDIR")), TEXT("Fonts"), TEXT("consolab.ttf"));
		return bBold ? Bold : Regular;
	}

	FSlateFontInfo Font(float Size, bool bBold)
	{
		const FString& Path = ConsolasPath(bBold);
		if (!Path.IsEmpty() && IFileManager::Get().FileExists(*Path))
		{
			return FSlateFontInfo(Path, FMath::RoundToInt(Size));
		}
		return FCoreStyle::GetDefaultFontStyle(bBold ? "Bold" : "Regular", FMath::RoundToInt(Size));
	}

	const FSlateBrush* Rounded(const FLinearColor& Fill, float Radius, const FLinearColor& Outline, float OutlineWidth)
	{
		// Les brosses doivent survivre aux widgets : cache par apparence
		static TMap<FString, TSharedPtr<FSlateRoundedBoxBrush>> Cache;
		const FString Key = FString::Printf(TEXT("%s|%.1f|%s|%.1f"), *Fill.ToString(), Radius, *Outline.ToString(), OutlineWidth);
		TSharedPtr<FSlateRoundedBoxBrush>& Brush = Cache.FindOrAdd(Key);
		if (!Brush.IsValid())
		{
			Brush = MakeShared<FSlateRoundedBoxBrush>(Fill, Radius, Outline, OutlineWidth);
		}
		return Brush.Get();
	}

	const FEditableTextBoxStyle& TextBoxStyle(float FontSize)
	{
		static TMap<int32, FEditableTextBoxStyle> Cache;
		const int32 Key = FMath::RoundToInt(FontSize);
		if (const FEditableTextBoxStyle* Found = Cache.Find(Key)) return *Found;

		const FSlateNoResource None;
		FEditableTextBoxStyle Style = FCoreStyle::Get().GetWidgetStyle<FEditableTextBoxStyle>("NormalEditableTextBox");
		Style.SetBackgroundImageNormal(None)
			.SetBackgroundImageHovered(None)
			.SetBackgroundImageFocused(None)
			.SetBackgroundImageReadOnly(None)
			.SetForegroundColor(FSlateColor(Text))
			.SetFocusedForegroundColor(FSlateColor(Text))
			.SetBackgroundColor(FSlateColor(FLinearColor::Transparent))
			.SetPadding(FMargin(16.f, 0.f))
			.SetFont(Font(FontSize));
		return Cache.Add(Key, Style);
	}

	const FButtonStyle& ButtonStyle()
	{
		static const FButtonStyle Style = FButtonStyle()
			.SetNormal(FSlateRoundedBoxBrush(FLinearColor::Transparent, 20.f, Text, 1.f))
			.SetHovered(FSlateRoundedBoxBrush(FLinearColor(1.f, 1.f, 1.f, 0.10f), 20.f, Text, 1.f))
			.SetPressed(FSlateRoundedBoxBrush(FLinearColor(1.f, 1.f, 1.f, 0.22f), 20.f, Accent, 1.f))
			.SetDisabled(FSlateRoundedBoxBrush(FLinearColor::Transparent, 20.f, Muted, 1.f))
			.SetNormalPadding(FMargin(16.f, 8.f))
			.SetPressedPadding(FMargin(16.f, 9.f, 16.f, 7.f));
		return Style;
	}

	const FSlateBrush* Image(const TCHAR* FileName, const FVector2D& Size)
	{
		static TMap<FString, TSharedPtr<FSlateImageBrush>> Cache;
		const FString Path = FPaths::ConvertRelativePathToFull(FPaths::ProjectContentDir() / TEXT("Slate/OnSuit") / FileName);
		if (TSharedPtr<FSlateImageBrush>* Found = Cache.Find(Path)) return Found->Get();
		if (!IFileManager::Get().FileExists(*Path))
		{
			UE_LOG(LogTemp, Warning, TEXT("[OnSuit] image introuvable : %s"), *Path);
			return nullptr;
		}
		return Cache.Add(Path, MakeShared<FSlateImageBrush>(Path, Size)).Get();
	}
}
