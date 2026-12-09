#include "cheats.hpp"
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
} // namespace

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
}
} // namespace PortCheats
