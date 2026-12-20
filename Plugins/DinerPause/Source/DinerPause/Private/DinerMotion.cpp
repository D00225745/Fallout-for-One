#include "DinerMotion.h"
#include "CoreMinimal.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimMontage.h"
#include "Animation/AnimSequence.h"
#include "Components/CapsuleComponent.h"
#include "Components/PointLightComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Actor.h"
#include "Kismet/GameplayStatics.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/UnrealType.h"

namespace DinerMotion {
namespace {
struct FBalloon {
    TWeakObjectPtr<UStaticMeshComponent> Mesh;
    FTransform AtRest;
    double Length;
    int32 Cluster;
};
struct FSeating {
    TWeakObjectPtr<USkeletalMeshComponent> Body, Outfit;
    FVector Home=FVector::ZeroVector;
    bool bInGame=false;

    void Bind(AActor* Guest,bool Gameplay) {
        TInlineComponentArray<USkeletalMeshComponent*> Pieces(Guest);
        for(auto* M:Pieces) {
            if(M->GetFName()==TEXT("Body"))Body=M;
            if(M->GetFName()==TEXT("Torso"))Outfit=M;
        }
        Home=Guest->GetActorLocation();
        bInGame=Gameplay;
    }

    // Both shots use the same fitted skirt. Follow the height of the hips
    // in the actual pose, including when the intro is skipped mid-movement.
    void Settle() {
        auto* M=Body.Get();auto* Dress=Outfit.Get();
        if(!M||!Dress||!M->GetOwner())return;
        auto* Guest=M->GetOwner();
        const float Height=float(M->GetSocketTransform(TEXT("pelvis"),RTS_Component).GetLocation().Z);
        const float Seated=bInGame?1.f:
            (M->GetComponentLocation().Y<210.?1.f-FMath::SmoothStep(47.f,76.f,Height):0.f);
        static const FName Drape(TEXT("SeatedDrape"));
        Dress->SetMorphTarget(Drape,Seated);
        // The intro moves the body relative to the actor. Carry its final
        // chair alignment across the cut, leaving the approach untouched.
        if(bInGame) {
            const FVector Seat(-613.,106.,3.8);
            if(!Guest->GetActorLocation().Equals(Seat,.01))
                Guest->SetActorLocationAndRotation(Seat,FRotator(0,-171.95,0));
        } else {
            const float Slide=1.f-FMath::SmoothStep(106.f,116.f,float(M->GetComponentLocation().Y));
            const FVector At=Home+FVector(10.92*Slide,0.,1.26)*Seated;
            if(!Guest->GetActorLocation().Equals(At,.01))Guest->SetActorLocation(At);
        }
    }
};
struct FDiningRoom {
    FSeating Opening, Play;
    TWeakObjectPtr<UStaticMeshComponent> Seat;

    // Keep the seat under the hips while Sequencer slides it into place.
    // Preserve the chair's existing horizontal movement and orientation.
    void SetSeatHeight() {
        if(auto* Chair=Seat.Get()) {
            FVector P=Chair->GetComponentLocation();
            if(FMath::Abs(P.Z+16.9)>.01){
                // Sequencer restores the original static mobility on skip
                // and on the cut to gameplay. Reapply only after a reset.
                if(Chair->Mobility!=EComponentMobility::Movable)
                    Chair->SetMobility(EComponentMobility::Movable);
                P.Z=-16.9;
                Chair->SetWorldLocation(P);
            }
        }
    }
    TWeakObjectPtr<UWorld> World;
    TWeakObjectPtr<AActor> Butler, Path;
    TWeakObjectPtr<USkeletalMeshComponent> Body;
    TStrongObjectPtr<UAnimMontage> Walk, Idle;
    TStrongObjectPtr<UAnimSequence> Service;
    TWeakObjectPtr<UPointLightComponent> JukeboxLight;
    TWeakObjectPtr<UStaticMeshComponent> Tumbler, Bottle;
    TWeakObjectPtr<USkeletalMeshComponent> IntroBody;
    TWeakObjectPtr<UStaticMeshComponent> IntroGlass;
    FTransform OriginalGrip=FTransform::Identity;
    float IntroWeight=0.f;
    TArray<FBalloon> Balloons;
    double Time=0;
    double LastYaw=0, GoalYaw=0, OriginYaw=0, TurnAge=1, Duration=0;
    float StepRate=1.f;
    float CounterWeight=0.f;
    FVector Home=FVector::ZeroVector;
    bool bReady=false, bTending=false;

    static UAnimMontage* Take(const TCHAR* Name) {
        const FString Id=FString::Printf(TEXT("/Game/Animations/LevelSequences/MontageSections/%s.%s"),Name,Name);
        return LoadObject<UAnimMontage>(nullptr,*Id);
    }

    // Both service props are the same models already in the room. Keep
    // their pivots locked to the knuckles, including during montage blends.
    UStaticMeshComponent* HandProp(UStaticMesh* Mesh,const TCHAR* Id) {
        if(!Mesh||!Body.IsValid()||!Butler.IsValid())return nullptr;
        auto* Prop=NewObject<UStaticMeshComponent>(Butler.Get(),FName(Id));
        Prop->SetMobility(EComponentMobility::Movable);
        Prop->SetStaticMesh(Mesh);
        Prop->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        Prop->SetGenerateOverlapEvents(false);
        Prop->SetCanEverAffectNavigation(false);
        Prop->SetCastShadow(false);
        Prop->SetVisibility(false);
        Prop->SetupAttachment(Body.Get(),TEXT("hand_r"));
        Prop->RegisterComponent();
        return Prop;
    }

    // Position around the item's centre, not the pivot at its base. The
    // hand opens before the next gesture, even if the user fast-forwards.
    static void Hold(UStaticMeshComponent* Prop,bool IsBottle,float Weight) {
        if(!Prop)return;
        if(Weight<=.001f){
            if(Prop->IsVisible())Prop->SetVisibility(false);
            return;
        }
        const float Size=(IsBottle?.72f:.58f)*Weight;
        const FVector Centre(-7.3,IsBottle?4.2:4.7,-.6);
        const FVector Pivot=Prop->GetStaticMesh()->GetBounds().Origin;
        const FTransform Local(FQuat::Identity,Centre-Pivot*Size,FVector(Size));
        if(!Prop->GetRelativeTransform().Equals(Local,.0001))Prop->SetRelativeTransform(Local);
        if(!Prop->IsVisible())Prop->SetVisibility(true);
    }

    void Props(UAnimInstance* Anim,UAnimMontage* Active) {
        const FName Id=Active?Active->GetFName():NAME_None;
        float T=Active?Anim->Montage_GetPosition(Active):0.f;
        float Grip=0.f,Pour=0.f;
        const bool Toby=Id==TEXT("AM_SirToby_Event"),Admiral=Id==TEXT("AM_Admiral_Event");
        const bool Winter=Id==TEXT("AM_MrWinterbottom_Event"),Pomeroy=Id==TEXT("AM_MrPomeroy_Event");
        // Raw sequence times. The Admiral continues a shared pour from 5 s.
        if(Toby||Admiral||Winter||Pomeroy||Id==TEXT("AM_PouringWine"))
            Pour=FMath::SmoothStep(1.65f,1.92f,T)*(1.f-FMath::SmoothStep(10.55f,10.85f,T));
        if(Toby||Admiral||Winter||Pomeroy) {
            T-=730.f/60.f;
            const float Start=Toby?2.22f:Admiral?2.42f:Winter?2.23f:3.35f;
            const float End=Toby?12.95f:Admiral?11.08f:Winter?9.20f:10.21f;
            Grip=FMath::SmoothStep(Start,Start+.25f,T)*(1.f-FMath::SmoothStep(End,End+(Pomeroy?.25f:.30f),T));
        }
        Hold(Tumbler.Get(),false,Grip);
        Hold(Bottle.Get(),true,Pour);
    }

    // The opening already has its own animated fingers and glass. Ease
    // the socket inward as the last finger joint curls around the rim.
    void AdjustIntro(float Dt) {
        auto* M=IntroBody.Get();auto* Glass=IntroGlass.Get();
        if(!M||!Glass||!M->GetOwner()||M->GetOwner()->IsHidden()||!Glass->IsVisible())return;
        const FTransform Hand=M->GetSocketTransform(TEXT("hand_r"));
        const FVector Knuckle=Hand.InverseTransformPosition(M->GetSocketLocation(TEXT("middle_03_r")));
        const float Bent=FMath::SmoothStep(-14.6f,-11.4f,float(Knuckle.X));
        IntroWeight=FMath::FInterpTo(IntroWeight,Bent,Dt,18.f);
        const FTransform Socket=M->GetSocketTransform(TEXT("hand_rSocket")).GetRelativeTransform(Hand);
        const FVector Scale=OriginalGrip.GetScale3D();
        const FVector Mid=Glass->GetStaticMesh()->GetBounds().Origin*Scale;
        const FTransform Aligned(FQuat::Identity,FVector(-7.10,6.65,-.45)-Mid,Scale);
        FTransform Pose;
        Pose.Blend(OriginalGrip,Aligned.GetRelativeTransform(Socket),IntroWeight);
        if(!Glass->GetRelativeTransform().Equals(Pose,.001))Glass->SetRelativeTransform(Pose);
    }

    // Only the two bunches next to the jukebox and door move. The existing
    // ceiling fan supplies a steady draft with a slower cross-current.
    void Dress(UWorld* W) {
        for(TActorIterator<AActor> It(W);It;++It) {
            if(It->GetClass()->GetFName()==TEXT("BP_MissSophie_C"))Opening.Bind(*It,false);
            if(It->GetClass()->GetFName()==TEXT("BP_MissSophieGameplay_C"))Play.Bind(*It,true);
            if(It->GetClass()->GetFName()!=TEXT("BP_James_C"))continue;
            TInlineComponentArray<UStaticMeshComponent*> Pieces(*It);
            for(auto* Prop:Pieces)if(Prop->GetFName()==TEXT("Glass")&&Prop->GetStaticMesh()&&
               Prop->GetAttachSocketName()==TEXT("hand_rSocket")) {
                IntroBody=Cast<USkeletalMeshComponent>(Prop->GetAttachParent());
                IntroGlass=Prop; OriginalGrip=Prop->GetRelativeTransform();
            }
        }
        for (TActorIterator<AStaticMeshActor> It(W);It;++It) {
            UStaticMeshComponent* M=It->GetStaticMeshComponent();
            if (!M||!M->GetStaticMesh()) continue;
            const FName Model=M->GetStaticMesh()->GetFName();
            if(Model==TEXT("SM_Vintage_Chair") && M->GetComponentLocation().Equals(FVector(-620,133.04,-1.86),.5)) {
                Seat=M;
            }
            if(Model==TEXT("SM_Bathroom_Water_Glass")&&!Tumbler.IsValid())
                Tumbler=HandProp(M->GetStaticMesh(),TEXT("ServiceGlass"));
            if(Model==TEXT("SM_Bottles_04")&&!Bottle.IsValid())
                Bottle=HandProp(M->GetStaticMesh(),TEXT("ServiceBottle"));
            if (Model==TEXT("Balloon1") && M->Mobility==EComponentMobility::Movable) {
                const FVector At=M->GetComponentLocation();
                Balloons.Add({M,M->GetComponentTransform(),FMath::Clamp(At.Z-35.,65.,210.),At.Y<0 ? 0:1});
            }
            if (Model==TEXT("SM_Jukebox_01a") && !JukeboxLight.IsValid()) {
                // A dim amber pool on the jukebox grille. Restrict its radius
                // to the back wall and nearby props. No extra shadow map.
                const auto Box=M->Bounds;
                auto* Glow=NewObject<UPointLightComponent>(*It);
                Glow->SetMobility(EComponentMobility::Movable);
                Glow->SetCastShadows(false);
                Glow->SetIntensityUnits(ELightUnits::Lumens);
                Glow->SetLightColor(FLinearColor(1.f,.32f,.075f));
                Glow->SetIntensity(9.f);
                Glow->SetAttenuationRadius(132.f);
                Glow->SetSourceRadius(14.f);
                Glow->SetWorldLocation(Box.Origin+FVector(-Box.BoxExtent.X-26.,0.,Box.BoxExtent.Z*.23));
                Glow->RegisterComponent();
                JukeboxLight=Glow;
            }
        }
    }

    bool FindCast(UWorld* W) {
        for(TActorIterator<AActor> It(W);It;++It) {
            if(It->GetClass()->GetFName()!=TEXT("BP_Butler_C"))continue;
            TInlineComponentArray<USkeletalMeshComponent*> Meshes(*It);
            for(USkeletalMeshComponent* M:Meshes) {
                if(M->GetFName()!=TEXT("James_Body"))continue;
                AActor* Spline=It->GetParentActor();
                if(!Spline||Spline->GetClass()->GetFName()!=TEXT("BP_Spline_C"))continue;
                Path=Spline; Butler=*It; Body=M;
                // Keep the spline's trigger collider on its authored route.
                // A visual turn or reach must not re-enter a gameplay volume.
                TInlineComponentArray<UCapsuleComponent*> Capsules(*It);
                for(auto* C:Capsules) if(C!=It->GetRootComponent()&&C->IsAttachedTo(M))
                    C->AttachToComponent(It->GetRootComponent(),FAttachmentTransformRules::KeepWorldTransform);
                GoalYaw=LastYaw=OriginYaw=M->GetRelativeRotation().Yaw;
                Home=M->GetRelativeLocation();
                Walk.Reset(Take(TEXT("AM_WalkingWithPlate1")));
                Idle.Reset(Take(TEXT("AM_JamesIdle")));
                Service.Reset(LoadObject<UAnimSequence>(nullptr,TEXT("/Game/Animations/Mixamo/Terribilis/James/Retargeted/Bartending_UE_Anim.Bartending_UE_Anim")));
                Dress(W);
                return true;
            }
        }
        return false;
    }

    void Air() {
        FQuat Wind[2];
        for(int32 I=0;I<2;++I) {
            const double T=Time+I*1.72;
            const double Across=1.38*FMath::Sin(T*1.24)+.36*FMath::Sin(T*2.39);
            const double Forward=.59*FMath::Sin(T*1.08+.6)+.25*FMath::Sin(T*2.07);
            Wind[I]=FRotator(Forward,0.,Across).Quaternion();
        }
        for(const FBalloon& B:Balloons) if(auto* M=B.Mesh.Get()) {
            const FQuat Tilt=Wind[B.Cluster];
            const FVector Cord(0,0,B.Length);
            M->SetWorldLocationAndRotation(B.AtRest.GetLocation()+Tilt.RotateVector(Cord)-Cord,Tilt*B.AtRest.GetRotation());
        }
        if(auto* Glow=JukeboxLight.Get()) {
            const float Lumens=9.f+1.4f*FMath::Sin(float(Time*1.02))+.65f*FMath::Sin(float(Time*2.48));
            if(FMath::Abs(Glow->Intensity-Lumens)>.12f) Glow->SetIntensity(Lumens);
        }
    }

    // The overlap graph owns the desired facing. Interpolate only the visual
    // mesh relative to the path so no input windows or route distances change.
    void Turn(USkeletalMeshComponent* M,float Dt) {
        FRotator R=M->GetRelativeRotation();
        if(FMath::Abs(FMath::FindDeltaAngleDegrees(LastYaw,R.Yaw))>.05) {
            OriginYaw=LastYaw;
            GoalYaw=OriginYaw+FMath::FindDeltaAngleDegrees(OriginYaw,R.Yaw);
            Duration=FMath::Clamp(.15+FMath::Abs(GoalYaw-OriginYaw)/355.,.20,.61);
            TurnAge=0;
        }
        if(TurnAge<Duration) {
            TurnAge=FMath::Min(Duration,TurnAge+double(Dt));
            const double U=TurnAge/Duration;
            R.Yaw=FMath::Lerp(OriginYaw,GoalYaw,U*U*(3.-2.*U));
            M->SetRelativeRotation(R);
        }
        LastYaw=M->GetRelativeRotation().Yaw;
    }

    void Animate(float Dt) {
        auto* M=Body.Get();auto* Spline=Path.Get();
        if(!M||!Spline||!Butler.IsValid()||Butler->IsHidden())return;
        Turn(M,Dt);
        auto* Anim=M->GetAnimInstance();
        if(!Anim||!Walk.IsValid()||!Idle.IsValid())return;
        auto* Moving=FindFProperty<FBoolProperty>(Spline->GetClass(),TEXT("CanMove"));
        auto* Speed=FindFProperty<FNumericProperty>(Spline->GetClass(),TEXT("SplineSpeed"));
        if(!Moving||!Speed||!Speed->IsFloatingPoint())return;
        const double Velocity=Moving->GetPropertyValue_InContainer(Spline)?
            Speed->GetFloatingPointPropertyValue(Speed->ContainerPtrToValuePtr<void>(Spline)):0.;
        const bool bMoving=Velocity>1.;
        // The settled two-stride loop is frames 170..330 of the 60 Hz take.
        // Its planted feet move back at about 96 cm/s in local space.
        constexpr float Begin=170.f/60.f,End=330.f/60.f;
        const float GoalRate=FMath::Clamp(float(Velocity/96.),.35f,2.2f);
        StepRate=bMoving?FMath::FInterpTo(StepRate,GoalRate,Dt,18.f):GoalRate;
        auto* Active=Anim->GetCurrentActiveMontage();
        Props(Anim,Active);
        bool Walking=Active&&(Active==Walk.Get()||Active->GetFName()==TEXT("James_Stiff_InPlace3_Montage"));
        const bool Resting=Active==Idle.Get();
        // The counter uses the existing retargeted take on the body, which
        // drives the jacket, shoes and head through their leader-pose links.
        const bool AtCounter=!bMoving && FMath::Abs(FMath::FindDeltaAngleDegrees(GoalYaw,-90.))<.2;
        // The last five seconds of this take work above the bar. Compensate
        // for its retargeted pelvis offset over the same interval as the blend.
        CounterWeight=FMath::Clamp(CounterWeight+(AtCounter?Dt/.34f:-Dt/.205f),0.f,1.f);
        const float Ease=FMath::SmoothStep(0.f,1.f,CounterWeight);
        if(auto* Parent=M->GetAttachParent()) {
            // Ease onto the outside of the two narrow table corners while
            // still walking. Feet stay fixed for the duration of each stop.
            const FVector P=Butler->GetActorLocation();
            const auto Stop=[P](double X,double Y) {
                return 1.-FMath::SmoothStep(13.,103.,FVector::Dist2D(P,FVector(X,Y,0.)));
            };
            const double Gap=20.*Stop(-508.,75.)-18.*Stop(-739.,-13.);
            const FVector Side=Parent->GetComponentTransform().InverseTransformVector(FVector(Gap,0,0));
            const FVector Bar=M->GetRelativeRotation().RotateVector(FVector(-10.,-13.,4.5))*Ease;
            const FVector Target=Home+Side+Bar;
            if(!M->GetRelativeLocation().Equals(Target,.001))M->SetRelativeLocation(Target);
        }
        if(!AtCounter)bTending=false;
        if(AtCounter&&!bTending&&Service.IsValid()&&Service->GetSkeleton()==Walk->GetSkeleton()&&(!Active||Walking||Resting)) {
            bTending=true;
            if(Service->GetPlayLength()>31.8f &&
               Anim->PlaySlotAnimationAsDynamicMontage(Service.Get(),TEXT("DefaultSlot"),.34f,.3f,1.f,1,-1.f,26.5f))return;
        }
        // Keep the action slot alive even in gaps between scripted montages.
        // Only replace our own locomotion, never a guest or trap performance.
        if(!Active||(Walking&&!bMoving)||(Resting&&bMoving)) {
            UAnimMontage* Next=bMoving?Walk.Get():Idle.Get();
            if(bMoving)StepRate=GoalRate;
            Anim->Montage_Play(Next,bMoving?StepRate:1.f,EMontagePlayReturnType::MontageLength,bMoving?Begin:0.f,false);
            Active=Next;Walking=bMoving;
        }
        if(Walking) {
            if(FMath::Abs(Anim->Montage_GetPlayRate(Active)-StepRate)>.001f)
                Anim->Montage_SetPlayRate(Active,StepRate);
            const float P=Anim->Montage_GetPosition(Active);
            if(P>=End) Anim->Montage_SetPosition(Active,Begin+FMath::Fmod(P-End,End-Begin));
            else if(P<Begin-.05f) Anim->Montage_SetPosition(Active,Begin);
        }
    }
};
static TUniquePtr<FDiningRoom> Room;
static FDelegateHandle TickHandle,CleanupHandle;
static void Update(UWorld* W,ELevelTick TickType,float Dt) {
    if(!W||!W->IsGameWorld()||!W->HasBegunPlay()||!W->GetGameViewport()||Dt<=0||UGameplayStatics::IsGamePaused(W))return;
    if(!Room||Room->World.Get()!=W) {
        Room=MakeUnique<FDiningRoom>(); Room->World=W;
    }
    if(!Room->bReady) {
        if(!W->GetMapName().EndsWith(TEXT("Fallout_P"))||!Room->FindCast(W))return;
        Room->bReady=true;
    }
    Room->Time+=Dt;
    Room->SetSeatHeight();
    Room->Opening.Settle();
    Room->Play.Settle();
    Room->Air();
    Room->AdjustIntro(Dt);
    Room->Animate(Dt);
}
}
void Install() {
    TickHandle=FWorldDelegates::OnWorldPostActorTick.AddStatic(&Update);
    CleanupHandle=FWorldDelegates::OnWorldCleanup.AddLambda([](UWorld* W,bool,bool){
        if(Room&&Room->World.Get()==W) Room.Reset();
    });
}
void Remove() {
    FWorldDelegates::OnWorldPostActorTick.Remove(TickHandle);
    FWorldDelegates::OnWorldCleanup.Remove(CleanupHandle);
    Room.Reset();
}
}
