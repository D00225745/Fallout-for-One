#include "CoreMinimal.h"
#include "DinerMotion.h"
#include "Blueprint/GameViewportSubsystem.h"
#include "Blueprint/UserWidget.h"
#include "Brushes/SlateRoundedBoxBrush.h"
#include "Components/AudioComponent.h"
#include "Components/Button.h"
#include "Components/TextBlock.h"
#include "Engine/Engine.h"
#include "Engine/Font.h"
#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "Framework/Application/IInputProcessor.h"
#include "Framework/Application/SlateApplication.h"
#include "GameFramework/PlayerController.h"
#include "InputCoreTypes.h"
#include "Kismet/GameplayStatics.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Modules/ModuleManager.h"
#include "Styling/CoreStyle.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/UnrealType.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScaleBox.h"
#include "Widgets/Layout/SSpacer.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SOverlay.h"
#include "Widgets/SWindow.h"
#include "Widgets/Text/STextBlock.h"

namespace Diner
{
enum class EPage : uint8 { Playing, Paused, Leave, Exit };

// Keep the game-specific widget names here. The score widget is also present
// before Play, whereas the jukebox is created only when the player starts.
constexpr const TCHAR* MusicClass = TEXT("/Game/Blueprint/Background_Music/W_Widget.W_Widget_C");
constexpr const TCHAR* IntroClass = TEXT("/Game/Blueprint/WBP_IntroSkip.WBP_IntroSkip_C");
constexpr const TCHAR* StartClass = TEXT("/Game/Blueprint/WBP_StartMenu.WBP_StartMenu_C");

static FLinearColor Paint(const TCHAR* Hex) { return FLinearColor::FromSRGBColor(FColor::FromHex(Hex)); }

class FMenu final : public IInputProcessor, public TSharedFromThis<FMenu>
{
    TWeakObjectPtr<UGameViewportSubsystem> Subsystem;
    TWeakObjectPtr<UGameViewportClient> Viewport;
    TWeakObjectPtr<UUserWidget> Jukebox, Intro;
    TWeakObjectPtr<APlayerController> Player;
    TWeakObjectPtr<UAudioComponent> PausedSong;
    TStrongObjectPtr<UFont> TitleFont;
    TWeakPtr<SWidget> PriorFocus;
    TSharedPtr<SWidget> Overlay;
    TSharedPtr<SBox> Host;
    TSharedPtr<SButton> First;
    EPage Page = EPage::Playing;
    bool bReturning = false, bOwnPause = false, bEscapeHeld = false;
    bool bCursor = false, bIgnoreInput = false, bFocusPending = false;
    EMouseCaptureMode CaptureMode = EMouseCaptureMode::NoCapture;
    EMouseLockMode LockMode = EMouseLockMode::DoNotLock;
    double SkipDeadline = 0;
    const FLinearColor Ink = Paint(TEXT("241C1A"));
    const FLinearColor Cream = Paint(TEXT("FFE9B7"));
    const FLinearColor Red = Paint(TEXT("AF2735"));
    const FLinearColor Apricot = Paint(TEXT("FFBD61"));
    FSlateRoundedBoxBrush Panel{Cream,20.f,Ink,6.f};
    FSlateRoundedBoxBrush Trim{Cream,13.f,Red,2.f};
    FButtonStyle Primary, Secondary, Compact;

    static FButtonStyle MakeStyle(FLinearColor Normal, FLinearColor Hover, FLinearColor Pressed, FLinearColor Stroke, float Radius)
    {
        FButtonStyle Result;
        Result.SetNormal(FSlateRoundedBoxBrush(Normal,Radius,Stroke,2.f));
        Result.SetHovered(FSlateRoundedBoxBrush(Hover,Radius,Stroke,2.f));
        Result.SetPressed(FSlateRoundedBoxBrush(Pressed,Radius,Stroke,2.f));
        Result.SetNormalPadding(FMargin(0));
        Result.SetPressedPadding(FMargin(0,2,0,0));
        return Result;
    }

    TSharedRef<SWidget> Label(const TCHAR* Text, float Size, FLinearColor Color, bool bVintage=false) const
    {
        const auto Font = bVintage && TitleFont.IsValid()
            ? FSlateFontInfo(TitleFont.Get(),Size)
            : FCoreStyle::GetDefaultFontStyle(TEXT("Bold"),Size);
        return SNew(STextBlock).Text(FText::FromString(Text)).Font(Font)
            .Justification(ETextJustify::Center).ColorAndOpacity(Color);
    }

    TSharedRef<SWidget> Checks() const
    {
        auto Rows = SNew(SVerticalBox);
        for (int32 Row=0; Row<2; ++Row)
        {
            auto Strip = SNew(SHorizontalBox);
            for (int32 Col=0; Col<22; ++Col)
            {
                Strip->AddSlot().FillWidth(1)
                [ SNew(SBorder).BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
                    .BorderBackgroundColor(((Col+Row)%2) ? Ink : Cream).Padding(0)
                    [ SNew(SSpacer).Size(FVector2D(1,16)) ] ];
            }
            Rows->AddSlot().AutoHeight()[Strip];
        }
        return Rows;
    }

    TSharedRef<SWidget> Action(const TCHAR* Text, const FOnClicked& Click, bool bPrimary)
    {
        auto Btn = SNew(SButton).ButtonStyle(bPrimary ? &Primary : &Secondary)
            .HAlign(HAlign_Center).VAlign(VAlign_Center).Cursor(EMouseCursor::Hand)
            .OnClicked(Click)[Label(Text,17,bPrimary ? Cream : Ink)];
        if (bPrimary) First=Btn;
        return SNew(SBox).HeightOverride(58)[Btn];
    }

    FReply ChangePage(EPage To)
    {
        Page=To;
        bFocusPending=true;
        const bool bPause = Page==EPage::Paused;
        const bool bQuit = Page==EPage::Exit;
        auto Body=SNew(SVerticalBox);
        Body->AddSlot().AutoHeight().HAlign(HAlign_Center).Padding(0,3,0,12)
            [Label(bPause ? TEXT("Paused") : bQuit ? TEXT("Quit game?") : TEXT("Leave game?"),39,Red,true)];
        Body->AddSlot().AutoHeight().Padding(0,0,0,20)[Checks()];
        if (bPause)
        {
            Body->AddSlot().AutoHeight().HAlign(HAlign_Center).Padding(0,0,0,15)
                [Label(TEXT("Click a trap or press 1 or 2 when prompted."),12,Ink)];
            Body->AddSlot().AutoHeight()[Action(TEXT("Resume"),FOnClicked::CreateSP(this,&FMenu::Resume),true)];
            Body->AddSlot().AutoHeight().Padding(0,10,0,0)
                [Action(TEXT("Main Menu"),FOnClicked::CreateSP(this,&FMenu::ChangePage,EPage::Leave),false)];
            Body->AddSlot().AutoHeight().Padding(0,10,0,0)
                [Action(TEXT("Quit to Desktop"),FOnClicked::CreateSP(this,&FMenu::ChangePage,EPage::Exit),false)];
        }
        else
        {
            Body->AddSlot().AutoHeight().HAlign(HAlign_Center).Padding(0,0,0,20)
                [Label(TEXT("Your current run will end."),15,Ink)];
            Body->AddSlot().AutoHeight()
                [Action(TEXT("Cancel"),FOnClicked::CreateSP(this,&FMenu::ChangePage,EPage::Paused),true)];
            Body->AddSlot().AutoHeight().Padding(0,10,0,0)
                [Action(bQuit ? TEXT("Quit to Desktop") : TEXT("Return to Main Menu"),FOnClicked::CreateSP(this,&FMenu::Confirm),false)];
        }
        Body->AddSlot().AutoHeight().HAlign(HAlign_Center).Padding(0,17,0,1)
            [Label(bPause ? TEXT("ESC   /   Resume") : TEXT("ESC   /   Back"),11,Red)];
        auto Card = SNew(SBox).WidthOverride(444)
          [SNew(SBorder).BorderImage(&Panel).Padding(11)
            [SNew(SBorder).BorderImage(&Trim).Padding(28,16)[Body]]];
        Host->SetContent(
            SNew(SBorder).BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
               .BorderBackgroundColor(FLinearColor(0.013f,0.008f,0.006f,0.72f))
               .Padding(22).HAlign(HAlign_Fill).VAlign(VAlign_Fill)
               .OnMouseButtonDown_Lambda([](const FGeometry&,const FPointerEvent&){return FReply::Handled();})
               [SNew(SScaleBox).Stretch(EStretch::ScaleToFit).StretchDirection(EStretchDirection::DownOnly)
                  .HAlign(HAlign_Center).VAlign(VAlign_Center)[Card]]);
        return FReply::Handled();
    }

    TWeakObjectPtr<UUserWidget> Score, Choice;
    TWeakObjectPtr<UTextBlock> Points, Track;
    TWeakObjectPtr<UButton> Skip, NextSong;
    FSlateRoundedBoxBrush Tab{Ink,12.f,Cream,2.f};
    bool bFast=false;
    double TipUntil=0;

    static UButton* FindButton(UUserWidget* UI, const TCHAR* Name)
    {
        return UI ? Cast<UButton>(UI->GetWidgetFromName(Name)) : nullptr;
    }

    // Stop at the next decision even if the player is still holding the button.
    // The existing Blueprint owns the normal press and release behaviour.
    void EndFast()
    {
        if (!bFast) return;
        bFast=false;
        if (Skip.IsValid()) Skip->OnReleased.Broadcast();
    }

    void BeginFast()
    {
        if (Page!=EPage::Playing || !Skip.IsValid() || Choice.IsValid() || bFast) return;
        bFast=true;
        Skip->OnPressed.Broadcast();
        // Very large world ticks can jump straight over a trigger volume.
        // Keep the walk and the trap detection in step on slower machines.
        if (bFast && Jukebox.IsValid())
            UGameplayStatics::SetGlobalTimeDilation(Jukebox.Get(),3.f);
    }

    FReply ChangeSong()
    {
        if (NextSong.IsValid()) NextSong->OnClicked.Broadcast();
        return FReply::Handled();
    }

    bool Pick(bool bLeft)
    {
        auto* Button=FindButton(Choice.Get(),bLeft ? TEXT("Button1") : TEXT("Button2"));
        if (!Button || !Button->GetIsEnabled() || !Button->IsVisible() || !Button->OnClicked.IsBound()) return false;
        Button->OnClicked.Broadcast();
        return true;
    }

    // Keep the original UMG widgets alive for their bindings and music logic.
    // If an asset changes, leave that part of the original interface available.
    TSharedRef<SWidget> Counter(bool bScore)
    {
        auto Text=SNew(STextBlock)
            .Font(FCoreStyle::GetDefaultFontStyle(TEXT("Bold"),15)).ColorAndOpacity(Cream)
            .Text_Lambda([this,bScore](){
                UTextBlock* Block=bScore ? Points.Get() : Track.Get();
                return Block ? Block->GetText() : FText::GetEmpty();
            });
        auto ActionButton=SNew(SButton).ButtonStyle(&Primary).IsFocusable(false)
            .OnPressed(bScore ? FSimpleDelegate::CreateSP(this,&FMenu::BeginFast) : FSimpleDelegate())
            .OnReleased(bScore ? FSimpleDelegate::CreateSP(this,&FMenu::EndFast) : FSimpleDelegate())
            .HAlign(HAlign_Center).VAlign(VAlign_Center).Cursor(EMouseCursor::Hand)
            [Label(bScore ? TEXT("Hold to skip ahead") : TEXT("Next song  >"),12,Cream)];
        if (bScore)
        {
            ActionButton->SetEnabled(TAttribute<bool>::CreateLambda([this](){ return !Choice.IsValid(); }));
        }
        else ActionButton->SetOnClicked(FOnClicked::CreateSP(this,&FMenu::ChangeSong));
        return SNew(SBorder).BorderImage(&Tab).Padding(15,6,6,6)
          [SNew(SHorizontalBox)
            +SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0,0,10,0)
                [Label(bScore ? TEXT("SCORE") : TEXT("JUKEBOX"),10,Apricot)]
            +SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0,0,14,0)[Text]
            +SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
              [SNew(SBox).HeightOverride(38).WidthOverride(bScore ? 170.f : 124.f)[ActionButton]]];
    }

    void ShowTab()
    {
        Page=EPage::Playing;
        First.Reset();
        bFocusPending=false;
        auto Bar=SNew(SOverlay).Visibility(EVisibility::SelfHitTestInvisible);
        if (Track.IsValid() && NextSong.IsValid())
            Bar->AddSlot().HAlign(HAlign_Left).VAlign(VAlign_Top).Padding(24,20)[Counter(false)];
        if (Points.IsValid() && Skip.IsValid())
            Bar->AddSlot().HAlign(HAlign_Right).VAlign(VAlign_Top).Padding(24,20)[Counter(true)];
        Bar->AddSlot().HAlign(HAlign_Center).VAlign(VAlign_Top).Padding(0,20)
          [ SNew(SBox).WidthOverride(160).HeightOverride(50)
            [ SNew(SButton).ButtonStyle(&Compact).IsFocusable(false)
                .HAlign(HAlign_Center).VAlign(VAlign_Center).Cursor(EMouseCursor::Hand)
                .OnClicked(this,&FMenu::Pause)
              [ SNew(SHorizontalBox)
                +SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)[Label(TEXT("II"),14,Apricot)]
                +SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(9,0,14,0)[Label(TEXT("Menu"),14,Cream)]
                +SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)[Label(TEXT("ESC"),10,Apricot)] ] ] ];
        Bar->AddSlot().HAlign(HAlign_Center).VAlign(VAlign_Top).Padding(0,94)
          [ SNew(SBorder).BorderImage(&Tab).Padding(20,9)
            .Visibility_Lambda([this](){
                return Choice.IsValid() || FPlatformTime::Seconds()<TipUntil ?
                    EVisibility::HitTestInvisible : EVisibility::Collapsed;
            })
            [ SNew(STextBlock).ColorAndOpacity(Cream).Font(FCoreStyle::GetDefaultFontStyle(TEXT("Bold"),15))
                .Text_Lambda([this](){
                    return FText::FromString(Choice.IsValid()
                        ? TEXT("1   Left       2   Right       |       Let the timer run out to pass")
                        : TEXT("Click a trap when the timer appears, or wait to let it pass."));
                }) ] ];
        Host->SetContent(Bar);
    }



    FReply Pause()
    {
        if (Page!=EPage::Playing || !Jukebox.IsValid() || !Viewport.IsValid()) return FReply::Handled();
        UWorld* W=Jukebox->GetWorld();
        APlayerController* PC=W ? W->GetFirstPlayerController() : nullptr;
        if (!PC || UGameplayStatics::IsGamePaused(W)) return FReply::Handled();
        if (!UGameplayStatics::SetGamePaused(W,true)) return FReply::Handled();
        EndFast();
        bOwnPause=true;
        Player=PC;
        auto& Slate=FSlateApplication::Get();
        PriorFocus=Slate.GetKeyboardFocusedWidget();
        bCursor=PC->bShowMouseCursor;
        CaptureMode=Viewport->GetMouseCaptureMode();
        LockMode=Viewport->GetMouseLockMode();
        bIgnoreInput=Viewport->IgnoreInput();
        // SpeedUp uses a held button. Releasing mouse capture can swallow its release.
        if (FMath::IsNearlyEqual(UGameplayStatics::GetGlobalTimeDilation(W),20.f))
            UGameplayStatics::SetGlobalTimeDilation(W,1.f);
        if (auto* SongProperty=FindFProperty<FObjectPropertyBase>(Jukebox->GetClass(),TEXT("CurrentActiveMusic")))
        {
            auto* Song=Cast<UAudioComponent>(SongProperty->GetObjectPropertyValue_InContainer(Jukebox.Get()));
            if (IsValid(Song) && Song->IsPlaying() && Song->GetPlayState()!=EAudioComponentPlayState::Paused)
            {
                PausedSong=Song;
                Song->SetPaused(true);
            }
        }
        Slate.ReleaseAllPointerCapture();
        PC->SetShowMouseCursor(true);
        PC->SetInputMode(FInputModeUIOnly().SetLockMouseToViewportBehavior(EMouseLockMode::DoNotLock));
        return ChangePage(EPage::Paused);
    }

    FReply Resume()
    {
        if (!bOwnPause || !Player.IsValid() || !Viewport.IsValid()) return FReply::Handled();
        APlayerController* PC=Player.Get();
        if (!UGameplayStatics::SetGamePaused(PC,false)) return FReply::Handled();
        bOwnPause=false;
        if (PausedSong.IsValid()) PausedSong->SetPaused(false);
        PausedSong.Reset();
        ShowTab();
        PC->SetShowMouseCursor(bCursor);
        if (bIgnoreInput) PC->SetInputMode(FInputModeUIOnly().SetLockMouseToViewportBehavior(LockMode));
        else if (bCursor) PC->SetInputMode(FInputModeGameAndUI().SetLockMouseToViewportBehavior(LockMode));
        else PC->SetInputMode(FInputModeGameOnly());
        Viewport->SetMouseCaptureMode(CaptureMode);
        Viewport->SetMouseLockMode(LockMode);
        if (auto Old=PriorFocus.Pin()) FSlateApplication::Get().SetKeyboardFocus(Old);
        else FSlateApplication::Get().SetAllUserFocusToGameViewport();
        PriorFocus.Reset();
        return FReply::Handled();
    }

    FReply Confirm()
    {
        if (!Player.IsValid()) return FReply::Handled();
        if (Page==EPage::Exit)
            UKismetSystemLibrary::QuitGame(Player.Get(),Player.Get(),EQuitPreference::Quit,false);
        else if (Page==EPage::Leave)
        {
            UWorld* W=Player->GetWorld();
            // Restart the map to remove all gameplay timers and QTEs. The next
            // intro's own Skip event will hand control to the normal main menu.
            bReturning=true;
            UGameplayStatics::SetGamePaused(W,false);
            bOwnPause=false;
            Detach();
            UGameplayStatics::OpenLevel(W,TEXT("Fallout_P"),true);
        }
        return FReply::Handled();
    }

    void Detach()
    {
        if (Viewport.IsValid() && Overlay.IsValid()) Viewport->RemoveViewportWidgetContent(Overlay.ToSharedRef());
        EndFast();
        Choice.Reset(); Track.Reset(); NextSong.Reset();
        Host.Reset(); Overlay.Reset(); First.Reset(); Viewport.Reset(); Jukebox.Reset();
        Player.Reset(); PriorFocus.Reset(); PausedSong.Reset(); TitleFont.Reset();
        bFocusPending=false;
        bOwnPause=false;
        Page=EPage::Playing;
    }

    void Added(UWidget* Widget, ULocalPlayer* Local)
    {
        UUserWidget* UI=Cast<UUserWidget>(Widget);
        UWorld* World=UI ? UI->GetWorld() : nullptr;
        if (!World || !World->IsGameWorld() || !World->GetGameViewport()) return;
        const FString Id=UI->GetClass()->GetPathName();
        const FName Kind=UI->GetClass()->GetFName();
        if (Kind==TEXT("WBP_Score_C"))
        {
            Score=UI;
            Points=Cast<UTextBlock>(UI->GetWidgetFromName(TEXT("TextBlock_4")));
            Skip=FindButton(UI,TEXT("Button_3"));
            if (Points.IsValid() && Skip.IsValid())
            {
                UI->SetRenderOpacity(0.f);
                UI->SetVisibility(ESlateVisibility::HitTestInvisible);
            }
            if (Host.IsValid() && Page==EPage::Playing) ShowTab();
        }
        if (Kind==TEXT("WBP_QTEBase_C"))
        {
            Choice=UI;
            EndFast();
        }
        if (Id==IntroClass && bReturning)
        {
            Intro=UI;
            SkipDeadline=FPlatformTime::Seconds()+5.0;
        }
        if (Id==StartClass) { bReturning=false; Intro.Reset(); }
        if (Id!=MusicClass) return;
        Detach();
        Jukebox=UI;
        Track=Cast<UTextBlock>(UI->GetWidgetFromName(TEXT("SongPlaying")));
        NextSong=FindButton(UI,TEXT("Button_7"));
        if (Track.IsValid() && NextSong.IsValid())
        {
            UI->SetRenderOpacity(0.f);
            UI->SetVisibility(ESlateVisibility::HitTestInvisible);
        }
        TipUntil=FPlatformTime::Seconds()+6.;
        Viewport=World->GetGameViewport();
        TitleFont.Reset(LoadObject<UFont>(nullptr,TEXT("/Game/Fallout_for_One/Fonts/RoyalVintage-w1mVw_Font.RoyalVintage-w1mVw_Font")));
        Host=SNew(SBox).Visibility(EVisibility::SelfHitTestInvisible);
        Overlay=Host;
        ShowTab();
        Viewport->AddViewportWidgetContent(Overlay.ToSharedRef(),10000);
    }

    void Removed(UWidget* Widget)
    {
        if (Widget==Choice.Get()) Choice.Reset();
        if (Widget==Score.Get())
        {
            EndFast();
            Score.Reset(); Points.Reset(); Skip.Reset();
            if (Host.IsValid() && Page==EPage::Playing) ShowTab();
        }
        if (Widget==Jukebox.Get()) Detach();
    }

public:
    void Begin()
    {
        Primary=MakeStyle(Red,Paint(TEXT("D83B40")),Ink,Ink,9.f);
        Secondary=MakeStyle(Paint(TEXT("FFF5DA")),Apricot,Paint(TEXT("DF9A51")),Ink,9.f);
        Compact=MakeStyle(Ink,Red,Ink,Cream,12.f);
        if (auto* S=UGameViewportSubsystem::Get())
        {
            Subsystem=S;
            S->OnWidgetAdded.AddSP(this,&FMenu::Added);
            S->OnWidgetRemoved.AddSP(this,&FMenu::Removed);
        }
    }
    void End()
    {
        if (Subsystem.IsValid())
        {
            Subsystem->OnWidgetAdded.RemoveAll(this);
            Subsystem->OnWidgetRemoved.RemoveAll(this);
        }
        Detach();
    }
    virtual void Tick(const float, FSlateApplication& Slate, TSharedRef<ICursor>) override
    {
        if (bReturning && Intro.IsValid())
        {
            if (FPlatformTime::Seconds()>SkipDeadline) { bReturning=false; Intro.Reset(); return; }
            if (const auto* Signal=FindFProperty<FMulticastDelegateProperty>(Intro->GetClass(),TEXT("OnSkipClicked")))
            {
                const auto* Bound=Signal->GetMulticastDelegate(Signal->ContainerPtrToValuePtr<void>(Intro.Get()));
                if (Bound && Bound->IsBound())
                {
                    FMulticastScriptDelegate Trigger=*Bound;
                    bReturning=false;
                    Intro.Reset();
#if ENGINE_MAJOR_VERSION == 5 && ENGINE_MINOR_VERSION < 8
                    Trigger.ProcessMulticastDelegate<UObject>(nullptr);
#else
                    Trigger.ProcessDelegate<UObject>(nullptr);
#endif
                }
            }
        }
        if (Overlay.IsValid() && (!Jukebox.IsValid() || !Viewport.IsValid())) Detach();
        if (bFocusPending && First.IsValid())
        {
            bFocusPending=false;
            Slate.SetKeyboardFocus(First,EFocusCause::SetDirectly);
        }
    }
    virtual bool HandleKeyDownEvent(FSlateApplication& Slate, const FKeyEvent& Key) override
    {
        if (!Jukebox.IsValid() || !Viewport.IsValid() ||
            Slate.IsDragDropping() || Slate.GetActiveModalWindow().IsValid() ||
            Viewport->GetWindow()!=Slate.GetActiveTopLevelWindow()) return false;
        if (Page==EPage::Playing && Choice.IsValid())
        {
            const bool bLeft=Key.GetKey()==EKeys::One || Key.GetKey()==EKeys::NumPadOne;
            const bool bRight=Key.GetKey()==EKeys::Two || Key.GetKey()==EKeys::NumPadTwo;
            if (bLeft || bRight) return Key.IsRepeat() || Pick(bLeft);
        }
        if (Key.GetKey()!=EKeys::Escape) return false;
        if (!Key.IsRepeat() && !bEscapeHeld)
        {
            bEscapeHeld=true;
            if (Page==EPage::Playing) Pause();
            else if (Page==EPage::Paused) Resume();
            else ChangePage(EPage::Paused);
        }
        return true;
    }
    virtual bool HandleKeyUpEvent(FSlateApplication&, const FKeyEvent& Key) override
    {
        if (Key.GetKey()!=EKeys::Escape || !bEscapeHeld) return false;
        bEscapeHeld=false;
        return true;
    }
};
}

class FDinerPauseModule : public IModuleInterface
{
    TSharedPtr<Diner::FMenu> Menu;
public:
    virtual void StartupModule() override
    {
        if (IsRunningCommandlet() || IsRunningDedicatedServer() || !FSlateApplication::IsInitialized()) return;
        Menu=MakeShared<Diner::FMenu>();
        Menu->Begin();
        DinerMotion::Install();
        FSlateApplication::Get().RegisterInputPreProcessor(Menu);
    }
    virtual void ShutdownModule() override
    {
        if (!Menu) return;
        DinerMotion::Remove();
        if (FSlateApplication::IsInitialized()) FSlateApplication::Get().UnregisterInputPreProcessor(Menu);
        Menu->End();
        Menu.Reset();
    }
};
IMPLEMENT_MODULE(FDinerPauseModule,DinerPause)
