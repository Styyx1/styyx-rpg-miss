#include "pch.h"

#include <exception>
#include <st-hooks.h>
#include <st-random.h>

#include "RE/A/ActorValueList.h"
#include "RE/M/MagicTarget.h"
#include "RE/P/PlayerCharacter.h"
#include "RE/P/Projectile.h"
#include "REX/REX/TOML.h"
#include "SKSE/API.h"
#include "SKSE/Impl/PCH.h"
#include "SKSE/Interfaces.h"


namespace RPGM
{

namespace DATA
{
inline constexpr auto TOML_P_D = "Data/SKSE/Plugins/hitormiss.toml";
inline constexpr auto TOML_P_C = "Data/SKSE/Plugins/hitormiss_custom.toml";

inline constexpr auto DODGE_EVENT_NAME      = "HOM_OnMeleeDodgeEvent";
inline constexpr auto MISS_EVENT_MELEE_NAME = "HOM_OnMeleeMissEvent";
inline constexpr auto MISS_EVENT_MAGIC_NAME = "HOM_OnMagicMissEvent";

inline auto HIT_CHANCE_BUFF = RE::ActorValue::kNone;

} // namespace DATA

namespace CONF
{

inline REX::TOML::F32<> default_miss_chance_player{"Settings", "fDefaultMissChancePlayer", 2.0f};
inline REX::TOML::F32<> default_miss_chance_npc{"Settings", "fDefaultMissChanceNPC", 2.0f};

inline void UpdateSettings(const bool a_save = false)
{
    auto t = REX::Singleton<REX::TOML::SettingStore>::GetSingleton();
    t->Init(DATA::TOML_P_D, DATA::TOML_P_C);
    if (a_save)
    {
        t->Save();
        return;
    }
    t->Load();
}
} // namespace CONF

struct ModEventDisp
{

    static void DispatchDodgedEvent(RE::Actor* a_dodger, RE::Actor* a_attacker)
    {
        const auto dodgeActorID = a_dodger ? a_dodger->GetFormID() : 0;
        const auto attackerID   = a_attacker ? a_attacker->GetFormID() : 0;

        auto snd = SKSE::GetModCallbackEventSource();
        const SKSE::ModCallbackEvent meleeEvent{.eventName = RE::BSFixedString(DATA::DODGE_EVENT_NAME),
                                                .strArg    = RE::BSFixedString(std::to_string(attackerID)),
                                                .numArg    = 0,
                                                .sender    = a_dodger};
        snd->SendEvent(&meleeEvent);
        return;
    }

    static void DispatchMissEvent(RE::Actor* a_missingAttacker, RE::Actor* a_target, bool a_melee = true)
    {

        const auto attackerID = a_missingAttacker ? a_missingAttacker->GetFormID() : 0;
        const auto targetID   = a_target ? a_target->GetFormID() : 0;

        auto snd = SKSE::GetModCallbackEventSource();

        if (a_melee)
        {
            const SKSE::ModCallbackEvent meleeMissEvent{.eventName = RE::BSFixedString(DATA::MISS_EVENT_MELEE_NAME),
                                                        .strArg    = RE::BSFixedString(std::to_string(targetID)),
                                                        .numArg    = 0.0f,
                                                        .sender    = a_missingAttacker};
            snd->SendEvent(&meleeMissEvent);
        }
        else
        {

            const SKSE::ModCallbackEvent magicMissEvent{.eventName = RE::BSFixedString(DATA::MISS_EVENT_MAGIC_NAME),
                                                        .strArg    = RE::BSFixedString(std::to_string(targetID)),
                                                        .numArg    = 0.0f,
                                                        .sender    = a_missingAttacker};
            snd->SendEvent(&magicMissEvent);
        }
    }
};

struct MeleeHitEventHook
{

    static void Call(RE::Actor* a_hitCauser, RE::Actor* a_hitTarget, RE::Projectile* a_projectile, bool a_isBow,
                     void* a_unkptr);
    static inline REL::Relocation<decltype(Call)> func;
};

/*

miss priorities:
1. blindness
2. dodge av
3. default miss chance

*/
void MeleeHitEventHook::Call(RE::Actor* a_hitCauser, RE::Actor* a_hitTarget, RE::Projectile* a_projectile, bool a_isBow,
                             void* a_unkptr)
{
    auto blindness = a_hitCauser->GetActorValue(RE::ActorValue::kBlindness);

    auto hitbuff = a_hitCauser->GetActorValue(DATA::HIT_CHANCE_BUFF);

    auto calced_blindness = std::clamp(blindness - hitbuff, 0.f, 100.f);

    // returning without calling origininal is a miss (gotta look into arrows at one point as well)


    if (RandomiserUtil::IsPercentageChanceFloat(calced_blindness))
    {
        if (a_hitCauser && a_hitTarget)
        {
            ModEventDisp::DispatchMissEvent(a_hitCauser, a_hitTarget);
        }
        return;
    }

    auto dodge_chance_av = RE::ActorValueList::LookupActorValueByName("HitDodgeChance");
    if (dodge_chance_av != RE::ActorValue::kTotal || dodge_chance_av != RE::ActorValue::kNone)
    {
        auto dodge_chance = a_hitTarget->GetActorValue(dodge_chance_av);
        if (RandomiserUtil::IsPercentageChanceFloat(dodge_chance))
        {
            if (a_hitCauser && a_hitTarget)
            {
                ModEventDisp::DispatchDodgedEvent(a_hitTarget, a_hitCauser);
            }
            return;
        }
    }

    auto def_miss = a_hitCauser->IsPlayerRef() ? CONF::default_miss_chance_player.GetValue()
                                               : CONF::default_miss_chance_npc.GetValue();

    logs::info("default miss chance is: {}", def_miss);

    if (RandomiserUtil::IsPercentageChanceFloat(def_miss))
    {
        if (a_hitCauser && a_hitTarget)
        {
            ModEventDisp::DispatchMissEvent(a_hitCauser, a_hitTarget);
        }
        return;
    }

    func(a_hitCauser, a_hitTarget, a_projectile, a_isBow, a_unkptr);
}

struct SpellRoll
{
    const RE::TESObjectREFR* caster;
    const RE::MagicItem* item;
    const RE::MagicTarget* target;
    std::chrono::steady_clock::time_point stamp;
    bool missed;
};
static inline std::vector<SpellRoll> g_rolls;

constexpr int64_t kSpellRollWindow = 30; // ms

struct MagicHitHook
{
    static bool Call(RE::MagicTarget* a_this, RE::MagicTarget::AddTargetData& a_data);
    static bool CasterMisses(const RE::MagicTarget* a_this, const RE::MagicTarget::AddTargetData& a_data);
    static inline REL::Relocation<decltype(Call)> func;
};
bool MagicHitHook::Call(RE::MagicTarget* a_this, RE::MagicTarget::AddTargetData& a_data)
{
    if (CasterMisses(a_this, a_data))
    {
        auto caster = a_data.caster->As<RE::Actor>();
        auto targ   = a_this->GetTargetAsActor();
        if (caster && targ)
        {
            ModEventDisp::DispatchMissEvent(caster, targ, false);
        }

        return false;
    }
    return func(a_this, a_data);
}
bool MagicHitHook::CasterMisses(const RE::MagicTarget* a_this, const RE::MagicTarget::AddTargetData& a_data)
{
    using clock        = std::chrono::steady_clock;
    constexpr auto win = std::chrono::milliseconds(kSpellRollWindow);

    if (!a_data.caster || !a_data.magicItem)
    {
        return false;
    }
    if (a_data.effect && !a_data.effect->IsHostile())
    {
        return false;
    }

    auto casterActor = a_data.caster->As<RE::Actor>();
    if (!casterActor)
    {
        return false;
    }

    const auto now = clock::now();

    auto spell = a_data.magicItem;

    auto canTypeMiss = [&](RE::MagicItem* a_mi)
    {
        using st  = RE::MagicSystem::SpellType;
        auto type = a_mi->GetSpellType();
        switch (type)
        {
            case st::kLeveledSpell:
            case st::kSpell:
            case st::kScroll:
            case st::kStaffEnchantment:
                return true;
            default:
                return false;
        }
    };

    if (!canTypeMiss(spell))
    {
        return false;
    }

    auto del = spell->GetDelivery();
    if (del != RE::MagicSystem::Delivery::kAimed && del != RE::MagicSystem::Delivery::kTargetActor)
    {
        return false;
    }

    const auto blindness = casterActor->GetActorValue(RE::ActorValue::kBlindness);

    auto hitbuff = casterActor->GetActorValue(DATA::HIT_CHANCE_BUFF);

    auto calced_blindness = std::clamp(blindness - hitbuff, 0.f, 100.f);

    if (blindness <= 0.0)
    {
        return false;
    }

    std::erase_if(g_rolls, [&](const SpellRoll& r) { return now - r.stamp > win; });

    for (const auto& r : g_rolls)
    {
        if (r.caster == a_data.caster && r.item == a_data.magicItem && r.target == a_this)
            return r.missed;
    }

    const bool missed = RandomiserUtil::IsPercentageChanceFloat(std::clamp(blindness - hitbuff, 0.f, 100.f));

    g_rolls.push_back({a_data.caster, a_data.magicItem, a_this, now, missed});
    return missed;
}


struct MagicHitEventHookPlayer
{
    static bool Call(RE::MagicTarget* a_this, RE::MagicTarget::AddTargetData& a_data) { return true; }
    static inline REL::Relocation<decltype(Call)> func;
};
struct MagicHitEventHookNPC
{
    static bool Call(RE::MagicTarget* a_this, RE::MagicTarget::AddTargetData& a_data) { return true; }
    static inline REL::Relocation<decltype(Call)> func;
};

} // namespace RPGM


void InstallHooks()
{
    HookUtils::WriteCall5<RPGM::MeleeHitEventHook>(RELOCATION_ID(37650, 38603), OFFSET(0x38B, 0x45a));
    HookUtils::WriteVFunc<RE::PlayerCharacter, 4, 0x1, RPGM::MagicHitHook>();
    HookUtils::WriteVFunc<RE::Character, 4, 0x1, RPGM::MagicHitHook>();
}

void OnDataLoaded()
{
    RPGM::DATA::HIT_CHANCE_BUFF = RE::ActorValueList::LookupActorValueByName("HitChanceBuff");
}

void Listener(SKSE::MessagingInterface::Message* a_msg)
{
    switch (a_msg->type)
    {
        case SKSE::MessagingInterface::kDataLoaded:
            OnDataLoaded();
            break;
        default:
            break;
    }
}

SKSEPluginLoad(const SKSE::LoadInterface* skse)
{
    Init(skse);
    RPGM::CONF::UpdateSettings();
    SKSE::AllocTrampoline(14 * 1);
    InstallHooks();
    if (!SKSE::GetMessagingInterface()->RegisterListener(Listener))
    {
        SKSE::stl::report_and_fail("Listener failed to register. Please report this to the author!");
    }
    return true;
}