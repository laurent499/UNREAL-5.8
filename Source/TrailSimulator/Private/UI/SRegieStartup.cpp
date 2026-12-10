#include "UI/SRegieStartup.h"
#include "UI/OnSuitStyle.h"

#include "Styling/CoreStyle.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SEditableTextBox.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScaleBox.h"
#include "Widgets/SCanvas.h"
#include "Widgets/Text/STextBlock.h"

namespace
{
	// Maquette 1920 x 1080 : colonne de 671 px à partir de x = 624
	constexpr float ColumnLeft = 624.f;
	constexpr float StartupColumnWidth = 671.f;
	constexpr float StartupFieldWidth = 658.f;
	constexpr float StartupFieldHeight = 50.f;
	constexpr float StartupLabelHeight = 28.f;
	constexpr float StartupLabelGap = 8.f;
	constexpr float FieldRadius = 20.f;
}

TSharedRef<SWidget> SRegieStartup::MakeField(const FString& Label, const FString& Value, const FText& Hint, TSharedPtr<SEditableTextBox>& OutBox)
{
	using namespace OnSuitStyle;
	return SNew(SVerticalBox)
		+ SVerticalBox::Slot()
		.AutoHeight()
		.Padding(0.f, 0.f, 0.f, StartupLabelGap)
		[
			SNew(SBox).HeightOverride(StartupLabelHeight).VAlign(VAlign_Center)
			[
				SNew(STextBlock)
				.Font(FontPx(24.f))
				.ColorAndOpacity(Text)
				.Text(FText::FromString(Label))
			]
		]
		+ SVerticalBox::Slot()
		.AutoHeight()
		[
			SNew(SBox).HeightOverride(StartupFieldHeight)
			[
				SNew(SBorder)
				.BorderImage(Rounded(FLinearColor::Transparent, FieldRadius, Text, 1.f))
				.Padding(0.f)
				.VAlign(VAlign_Center)
				[
					SAssignNew(OutBox, SEditableTextBox)
					.Style(&TextBoxStyle(20.f))
					.Text(FText::FromString(Value))
					.HintText(Hint)
					.SelectAllTextWhenFocused(true)
				]
			]
		];
}

TSharedRef<SWidget> SRegieStartup::MakeButton(const FString& Label, FOnValues* Target)
{
	using namespace OnSuitStyle;
	return SNew(SBox)
		.WidthOverride(178.f)
		.HeightOverride(StartupFieldHeight)
		[
			SNew(SButton)
			.ButtonStyle(&ButtonStyle())
			.HAlign(HAlign_Center)
			.VAlign(VAlign_Center)
			.OnClicked_Lambda([this, Target]()
			{
				Target->ExecuteIfBound(Read());
				return FReply::Handled();
			})
			[
				SNew(STextBlock)
				.Font(FontPx(20.f))
				.ColorAndOpacity(Text)
				.Text(FText::FromString(Label))
			]
		];
}

void SRegieStartup::Construct(const FArguments& InArgs)
{
	using namespace OnSuitStyle;
	OnSave = InArgs._OnSave;
	OnLaunch = InArgs._OnLaunch;
	const FRegieStartupValues& V = InArgs._Initial;

	TSharedRef<SCanvas> Canvas = SNew(SCanvas);

	// Titre onSuit (image : la police de la maquette n'est pas installée sur les postes)
	if (const FSlateBrush* TitleBrush = Image(TEXT("onsuit_title.png"), FVector2D(326.f, 81.f)))
	{
		Canvas->AddSlot().Position(FVector2D(797.f, 137.f)).Size(FVector2D(326.f, 81.f))[ SNew(SImage).Image(TitleBrush) ];
	}
	else
	{
		Canvas->AddSlot().Position(FVector2D(ColumnLeft, 110.f)).Size(FVector2D(StartupColumnWidth, 110.f))
		[
			SNew(STextBlock).Font(FontPx(96.f, true)).ColorAndOpacity(Title).Justification(ETextJustify::Center)
			.Text(FText::FromString(TEXT("onSuit")))
		];
	}

	// Filets jaunes
	Canvas->AddSlot().Position(FVector2D(ColumnLeft, 238.f)).Size(FVector2D(StartupColumnWidth, 13.f))[ SNew(SBorder).BorderImage(Rounded(Accent, 6.5f)) ];
	Canvas->AddSlot().Position(FVector2D(ColumnLeft, 657.f)).Size(FVector2D(StartupColumnWidth, 13.f))[ SNew(SBorder).BorderImage(Rounded(Accent, 6.5f)) ];

	// Champs
	Canvas->AddSlot().Position(FVector2D(ColumnLeft, 289.f)).Size(FVector2D(184.f, StartupLabelHeight + StartupLabelGap + StartupFieldHeight))
	[
		MakeField(TEXT("id régie"), V.RegieId, FText::FromString(TEXT("2")), RegieBox)
	];
	Canvas->AddSlot().Position(FVector2D(ColumnLeft + 184.f + 24.f, 289.f)).Size(FVector2D(StartupFieldWidth - 184.f - 24.f, StartupLabelHeight + StartupLabelGap + StartupFieldHeight))
	[
		MakeField(TEXT("clé de régie"), V.Key, FText::FromString(TEXT("page Régies du serveur")), KeyBox)
	];
	Canvas->AddSlot().Position(FVector2D(ColumnLeft, 405.f)).Size(FVector2D(StartupFieldWidth, StartupLabelHeight + StartupLabelGap + StartupFieldHeight))
	[
		MakeField(TEXT("ip serveur"), V.Server, FText::FromString(TEXT("192.168.88.10")), ServerBox)
	];
	Canvas->AddSlot().Position(FVector2D(ColumnLeft, 521.f)).Size(FVector2D(StartupFieldWidth, StartupLabelHeight + StartupLabelGap + StartupFieldHeight))
	[
		MakeField(TEXT("url stream"), V.SRTURL, FText::FromString(TEXT("srt://192.168.88.129:7029  (vide : celle de la map)")), SRTBox)
	];

	// Boutons
	Canvas->AddSlot().Position(FVector2D(746.f, 695.f)).Size(FVector2D(178.f, StartupFieldHeight))[ MakeButton(TEXT("sauvegarder"), &OnSave) ];
	Canvas->AddSlot().Position(FVector2D(950.f, 695.f)).Size(FVector2D(178.f, StartupFieldHeight))[ MakeButton(TEXT("suis y !"), &OnLaunch) ];

	// Message (enregistré, erreur)
	Canvas->AddSlot().Position(FVector2D(ColumnLeft, 765.f)).Size(FVector2D(StartupColumnWidth, 40.f))
	[
		SAssignNew(MessageText, STextBlock)
		.Font(FontPx(18.f))
		.ColorAndOpacity(Muted)
		.Justification(ETextJustify::Center)
	];

	// Logo LTV PROD
	if (const FSlateBrush* LogoBrush = Image(TEXT("ltvprod_logo.png"), FVector2D(313.f, 211.f)))
	{
		Canvas->AddSlot().Position(FVector2D(805.f, 869.f)).Size(FVector2D(313.f, 211.f))[ SNew(SImage).Image(LogoBrush) ];
	}

	ChildSlot
	[
		SNew(SBorder)
		.BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
		.BorderBackgroundColor(Background)
		.Padding(0.f)
		[
			SNew(SScaleBox)
			.Stretch(EStretch::ScaleToFit)
			[
				SNew(SBox).WidthOverride(1920.f).HeightOverride(1080.f)
				[
					Canvas
				]
			]
		]
	];
}

TSharedPtr<SWidget> SRegieStartup::GetFirstField() const
{
	return RegieBox;
}

FRegieStartupValues SRegieStartup::Read() const
{
	FRegieStartupValues V;
	V.RegieId = RegieBox->GetText().ToString().TrimStartAndEnd();
	V.Key = KeyBox->GetText().ToString().TrimStartAndEnd();
	V.Server = ServerBox->GetText().ToString().TrimStartAndEnd();
	V.SRTURL = SRTBox->GetText().ToString().TrimStartAndEnd();
	return V;
}

void SRegieStartup::SetMessage(const FText& Message, bool bError)
{
	if (MessageText.IsValid())
	{
		MessageText->SetText(Message);
		MessageText->SetColorAndOpacity(bError ? OnSuitStyle::Fail : OnSuitStyle::Muted);
	}
}
