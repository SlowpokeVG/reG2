#include "cheats.hpp"
#include "Car.hpp"
#include "Char_Pool.hpp"
#include "Frontend.hpp"
#include "Game.hpp"
#include "Ped.hpp"
#include "Player.hpp"
#include "Weapon.hpp"
#include "WeaponManager.hpp"
#include "debug.hpp"
#include "saves.hpp"
#include "settings.hpp"
#include "winmain.hpp"

namespace PortCheats
{
namespace
{
// The player's invulnerability while GOD MODE is on: the game's do_invulnerable's (Ped::StateMachineTick), which never
// counts down.
const u16 kGodInvulnerability = 9999;
bool sGod;

// The original's cheat flags: as the frontend's codes left them when the game started (sBase), and what the settings
// have put in since (sOn). A flag is the code's or the setting's; turned off, the setting undoes only what it did.
struct Flags
{
    bool mKeep;
    bool mElectro;
    bool mFlame;
    bool mDouble;
    bool mInvisible;
    bool mJail;
    bool mShop;
    bool mElvis;
    bool mMuggers;
    bool mNaked;
    bool mMini;
};
Flags sBase;
Flags sOn;
bool sStarted; // BeforeGame ran for a single player game but a replay, Reset not yet

// What a setting changed, to put back as it goes off: the car manager's free shopping (the secrets' reward, Car.cpp, or the
// code's), the ped manager's muggers (a script's), the electrogun's and the flamethrower's ammo, the jail card held.
bool sShopBefore;
char_type sMuggersBefore;
u16 sAmmoBefore[2];
bool sJailBefore;

// ENDLESS AMMO's weapons, by its bits.
const s32 kAmmoWeapons[2] = {weapon_type::shocker, weapon_type::flamethrower};

void SetFlags(const Flags& flags)
{
    bKeep_weapons_after_death = flags.mKeep;
    gCheatUnlimitedElectroGun = flags.mElectro;
    gCheatUnlimitedFlameThrower = flags.mFlame;
    gCheatUnlimitedDoubleDamage = flags.mDouble;
    gCheatInvisibility = flags.mInvisible;
    gCheatUnlimitedJailCard = flags.mJail;
    bDo_free_shopping = flags.mShop;
    gCheatOnlyElvisPeds = flags.mElvis;
    gCheatOnlyMuggerPeds = flags.mMuggers;
    gCheatNakedPeds = flags.mNaked;
    gCheatMiniCars = flags.mMini;
}

// The cheats that are only a flag read as it matters: the flag is the code's or the setting's.
void SetPlainFlags()
{
    bKeep_weapons_after_death = sBase.mKeep || PortSettings::KeepWeapons();
    gCheatOnlyElvisPeds = sBase.mElvis || PortSettings::OnlyElvis();
    gCheatNakedPeds = sBase.mNaked || PortSettings::NakedPeds();
    gCheatMiniCars = sBase.mMini || PortSettings::MiniCars();
}

// A power-up the cheat keeps (DOUBLE DAMAGE, INVISIBILITY): its timer stays full while the flag is on (Player::UpdatePowerUps)
// and death keeps it (ClearPowerUps); collected again if anything cleared it, ended as the setting goes off.
void KeepPowerUp(Player* pPlayer, bool want, bool base, bool* pOn, bool* pFlag, s32 index)
{
    *pFlag = base || want;
    if (want && !pPlayer->HasPowerUp(index))
    {
        pPlayer->CollectPowerUp(index);
    }
    else if (!want && *pOn && !base && pPlayer->HasPowerUp(index))
    {
        pPlayer->mPowerUpTimers[index] = 0;
        if (index == power_up_indices::Invisibility_11)
        {
            pPlayer->mPlayerPed->SetVisible();
        }
    }
    *pOn = want;
}

void SyncCheats(Player* pPlayer)
{
    SetPlainFlags();

    // ENDLESS AMMO: VOLTFEST's and FLAMEON's infinite ammo (Player::ApplyCheats), again whenever it is not (a church save
    // loaded); off, the ammo there was before.
    const s32 ammo = PortSettings::EndlessAmmo();
    bool* const pOn[2] = {&sOn.mElectro, &sOn.mFlame};
    bool* const pFlag[2] = {&gCheatUnlimitedElectroGun, &gCheatUnlimitedFlameThrower};
    const bool base[2] = {sBase.mElectro, sBase.mFlame};
    for (s32 i = 0; i < 2; i++)
    {
        const bool want = (ammo >> i) & 1;
        // NULL in a kill frenzy with another weapon: done once it is back.
        Weapon* pWeapon = pPlayer->mWeapons[kAmmoWeapons[i]];
        *pFlag[i] = base[i] || want;
        if (want && pWeapon && !pWeapon->is_infinite_ammo())
        {
            if (!*pOn[i])
            {
                sAmmoBefore[i] = pWeapon->get_ammo();
                *pOn[i] = true;
            }
            pWeapon->set_infinite_ammo();
        }
        else if (!want && *pOn[i] && pWeapon)
        {
            if (!base[i] && pWeapon->is_infinite_ammo())
            {
                pWeapon->SetAmmo(sAmmoBefore[i]);
            }
            *pOn[i] = false;
        }
    }

    KeepPowerUp(pPlayer, PortSettings::DoubleDamage(), sBase.mDouble, &sOn.mDouble, &gCheatUnlimitedDoubleDamage,
                power_up_indices::DoubleDamage_7);
    KeepPowerUp(pPlayer, PortSettings::Invisibility(), sBase.mInvisible, &sOn.mInvisible, &gCheatInvisibility,
                power_up_indices::Invisibility_11);

    // NO LOSS IF BUSTED: the unlimited jail card, never used up (Player.cpp); off, taken back unless it was held before.
    const bool jail = PortSettings::JailCard();
    gCheatUnlimitedJailCard = sBase.mJail || jail;
    if (jail && !sOn.mJail)
    {
        sJailBefore = pPlayer->HasPowerUp(power_up_indices::JailCard_4);
    }
    if (jail && !pPlayer->HasPowerUp(power_up_indices::JailCard_4))
    {
        pPlayer->CollectPowerUp(power_up_indices::JailCard_4);
    }
    else if (!jail && sOn.mJail && !sBase.mJail && !sJailBefore)
    {
        pPlayer->mPowerUpTimers[power_up_indices::JailCard_4] = 0;
    }
    sOn.mJail = jail;

    // FREE CAR SHOPS: the car manager's copy of EATSOUP's flag (CarManager's constructor).
    const bool shop = PortSettings::FreeShopping();
    bDo_free_shopping = sBase.mShop || shop;
    if (gCarManager_6C && shop != sOn.mShop)
    {
        if (shop)
        {
            sShopBefore = gCarManager_6C->mDoFreeShopping;
            gCarManager_6C->mDoFreeShopping = true;
        }
        else if (!sBase.mShop)
        {
            gCarManager_6C->mDoFreeShopping = sShopBefore;
        }
        sOn.mShop = shop;
    }

    // MUGGERS EVERYWHERE: BUCKFAST's, the ped manager's flag set once (Player::ApplyCheats); off, as it was.
    const bool muggers = PortSettings::Muggers();
    gCheatOnlyMuggerPeds = sBase.mMuggers || muggers;
    if (gPedManager && muggers != sOn.mMuggers)
    {
        if (muggers)
        {
            sMuggersBefore = gPedManager->mMakeAllMuggers;
            gPedManager->mMakeAllMuggers = true;
        }
        else if (!sBase.mMuggers)
        {
            gPedManager->mMakeAllMuggers = sMuggersBefore;
        }
        sOn.mMuggers = muggers;
    }
}
} // namespace

void BeforeGame()
{
    sStarted = !IsNetworkGame() && !PortSaves::Replaying();
    if (!sStarted)
    {
        return;
    }
    sBase.mKeep = bKeep_weapons_after_death;
    sBase.mElectro = gCheatUnlimitedElectroGun;
    sBase.mFlame = gCheatUnlimitedFlameThrower;
    sBase.mDouble = gCheatUnlimitedDoubleDamage;
    sBase.mInvisible = gCheatInvisibility;
    sBase.mJail = gCheatUnlimitedJailCard;
    sBase.mShop = bDo_free_shopping;
    sBase.mElvis = gCheatOnlyElvisPeds;
    sBase.mMuggers = gCheatOnlyMuggerPeds;
    sBase.mNaked = gCheatNakedPeds;
    sBase.mMini = gCheatMiniCars;
    sOn = Flags();
    // The plain flags before the level's first peds and cars; the others after its first step (SyncCheats), the codes' at
    // its start (Player::ApplyCheats).
    SetPlainFlags();
}

void Reset()
{
    if (sStarted)
    {
        SetFlags(sBase);
        sStarted = false;
    }
}

void AfterStep()
{
    Player* pPlayer = gGame_0x40 ? gGame_0x40->mLocalPlayer : NULL;
    Ped* pPed = pPlayer ? pPlayer->mPlayerPed : NULL;
    if (!pPed || IsNetworkGame() || PortSaves::Replaying())
    {
        return;
    }

    // GOD MODE off ends its invulnerability at once, but the cheat's (do_invulnerable) or a power-up's still to run
    // (counting down from less).
    const bool god = PortSettings::GodMode();
    if (god)
    {
        pPed->mInvulnerability = kGodInvulnerability;
    }
    else if (sGod && !bDo_invulnerable && pPed->mInvulnerability == kGodInvulnerability)
    {
        pPed->ClearInvulnerable();
    }
    sGod = god;

    // ALL WEAPONS: GODOFGTA's (Player::Player), each with its most ammo, full again after a shot.
    if (PortSettings::AllWeapons() && !pPlayer->mWastedOrBusted)
    {
        for (s32 i = weapon_type::pistol; i < weapon_type::weapon_11; i++)
        {
            Weapon* pWeapon = pPlayer->mWeapons[i];
            const u8 max = gWeapon_8->get_max_ammo_capacity(i);
            if (i != weapon_type::electro_batton && pWeapon && !pWeapon->is_infinite_ammo() && pWeapon->get_ammo_clips() < max)
            {
                pWeapon->set_ammo_clips(max);
            }
        }
    }

    if (sStarted)
    {
        SyncCheats(pPlayer);
    }
}
} // namespace PortCheats
