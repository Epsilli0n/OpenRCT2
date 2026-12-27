/*****************************************************************************
 * Copyright (c) 2014-2026 OpenRCT2 developers
 *
 * For a complete list of all authors, please refer to contributors.md
 * Interested in contributing? Visit https://github.com/OpenRCT2/OpenRCT2
 *
 * OpenRCT2 is licensed under the GNU General Public License version 3.
 *****************************************************************************/

#include "GuestLeaveReason.h"

#include "../GameState.h"
#include "../core/DataSerialiser.h"
#include "../entity/Guest.h"
#include "../localisation/Formatting.h"
#include "../localisation/StringIds.h"

namespace OpenRCT2::GuestLeaveReason
{
    // Thresholds used by the stay-or-leave decision in Guest.cpp.
    constexpr uint8_t kMinHappiness = 45;
    constexpr uint8_t kMinEnergy = 55;
    constexpr money64 kMinCash = 5.00_GBP;
    constexpr uint8_t kMinHappinessNoMoney = 60;
    constexpr uint8_t kMinEnergyNoMoney = 70;

    static std::deque<Event> _events;
    static uint64_t _latestSequence{};
    static std::array<uint32_t, static_cast<size_t>(Trigger::count)> _triggerTotals{};
    static std::array<uint32_t, 3> _lowStatTotals{};
    static bool _watching{};

    Reason MakeReason(const Guest& guest, Trigger trigger)
    {
        Reason reason;
        reason.peepId = guest.peepId;
        reason.trigger = trigger;
        reason.happiness = guest.happiness;
        reason.energy = guest.energy;
        reason.cash = guest.cashInPocket;
        reason.tick = getGameState().currentTicks;
        if (const auto entryTime = guest.getParkEntryTime(); entryTime != -1)
            reason.timeInPark = static_cast<uint16_t>((reason.tick - entryTime) >> 11);
        return reason;
    }

    Reason MakeLowStatsReason(const Guest& guest)
    {
        auto reason = MakeReason(guest, Trigger::lowStats);
        if (getGameState().park.flags.has(ParkFlag::noMoney))
        {
            reason.happinessThreshold = kMinHappinessNoMoney;
            reason.energyThreshold = kMinEnergyNoMoney;
        }
        else
        {
            reason.happinessThreshold = kMinHappiness;
            reason.energyThreshold = kMinEnergy;
            reason.cashThreshold = kMinCash;
            if (guest.cashInPocket < kMinCash)
                reason.lowStats |= LowStat::kCash;
        }
        if (guest.happiness < reason.happinessThreshold)
            reason.lowStats |= LowStat::kHappiness;
        if (guest.energy < reason.energyThreshold)
            reason.lowStats |= LowStat::kEnergy;
        return reason;
    }

    void Set(Guest& guest, const Reason& reason)
    {
        auto& reasons = getGameState().guestLeaveReasons.reasons;
        auto [it, inserted] = reasons.try_emplace(guest.id, reason);
        if (!inserted)
        {
            if (it->second.peepId == guest.peepId)
                return;
            it->second = reason;
        }

        ++_triggerTotals[static_cast<size_t>(reason.trigger)];
        for (size_t i = 0; i < _lowStatTotals.size(); ++i)
            if (reason.lowStats & (1 << i))
                ++_lowStatTotals[i];

        _events.push_back({ ++_latestSequence, guest.id, guest.getName(), reason });
        if (_events.size() > kMaxEvents)
            _events.pop_front();
    }

    void Forget(EntityId guest)
    {
        getGameState().guestLeaveReasons.reasons.erase(guest);
    }

    const Reason* Get(const Guest& guest)
    {
        const auto& reasons = getGameState().guestLeaveReasons.reasons;
        auto it = reasons.find(guest.id);
        return it == reasons.end() || it->second.peepId != guest.peepId ? nullptr : &it->second;
    }

    bool IsLeaving(const Guest& guest)
    {
        return guest.peepFlags.has(PeepFlag::leavingPark) || guest.state == PeepState::leavingPark;
    }

    static std::string DescribeLowStats(const Reason& reason)
    {
        std::string stats;
        auto append = [&stats](const std::string& text) {
            if (!stats.empty())
                stats += ", ";
            stats += text;
        };
        if (reason.lowStats & LowStat::kHappiness)
            append(FormatStringID(
                STR_GUEST_LEAVE_REASON_HAPPINESS, static_cast<uint16_t>(reason.happiness),
                static_cast<uint16_t>(reason.happinessThreshold)));
        if (reason.lowStats & LowStat::kEnergy)
            append(FormatStringID(
                STR_GUEST_LEAVE_REASON_ENERGY, static_cast<uint16_t>(reason.energy),
                static_cast<uint16_t>(reason.energyThreshold)));
        if (reason.lowStats & LowStat::kCash)
            append(FormatStringID(
                STR_GUEST_LEAVE_REASON_CASH, static_cast<int64_t>(reason.cash), static_cast<int64_t>(reason.cashThreshold)));
        return FormatStringID(STR_GUEST_LEAVE_REASON_LOW_STATS, stats.c_str());
    }

    std::string Describe(const Reason& reason)
    {
        switch (reason.trigger)
        {
            case Trigger::lowStats:
                return DescribeLowStats(reason);
            case Trigger::noRideFound:
                return FormatStringID(STR_GUEST_LEAVE_REASON_NO_RIDE, reason.timeInPark);
            case Trigger::sendAllGuestsHome:
                return FormatStringID(STR_GUEST_LEAVE_REASON_CHEAT);
            case Trigger::plugin:
                return FormatStringID(STR_GUEST_LEAVE_REASON_PLUGIN);
            case Trigger::easterEggName:
                return FormatStringID(STR_GUEST_LEAVE_REASON_EASTER_EGG);
            case Trigger::wanderedOutWhileClosed:
                return FormatStringID(STR_GUEST_LEAVE_REASON_WANDERED_OUT);
            case Trigger::turnedAwayParkClosed:
                return FormatStringID(STR_GUEST_LEAVE_REASON_PARK_CLOSED);
            case Trigger::turnedAwayNoPath:
                return FormatStringID(STR_GUEST_LEAVE_REASON_NO_PATH);
            case Trigger::turnedAwayEntranceFee:
                return FormatStringID(
                    STR_GUEST_LEAVE_REASON_ENTRANCE_FEE, static_cast<int64_t>(reason.cashThreshold),
                    static_cast<int64_t>(reason.cash));
            case Trigger::unknown:
            case Trigger::count:
                break;
        }
        return FormatStringID(STR_GUEST_LEAVE_REASON_UNKNOWN);
    }

    std::string DescribeGuest(const Guest& guest)
    {
        if (!IsLeaving(guest))
            return {};
        const auto* reason = Get(guest);
        return reason != nullptr ? Describe(*reason) : FormatStringID(STR_GUEST_LEAVE_REASON_UNKNOWN);
    }

    std::string FormatEvent(const Event& event)
    {
        return event.guestName + " (#" + std::to_string(event.guest.ToUnderlying()) + "): " + Describe(event.reason);
    }

    const char* GetTriggerName(Trigger trigger)
    {
        switch (trigger)
        {
            case Trigger::lowStats:
                return "Low stats";
            case Trigger::noRideFound:
                return "No ride found";
            case Trigger::sendAllGuestsHome:
                return "Send all guests home cheat";
            case Trigger::plugin:
                return "Plugin";
            case Trigger::easterEggName:
                return "Easter egg name";
            case Trigger::wanderedOutWhileClosed:
                return "Walked out while park closed";
            case Trigger::turnedAwayParkClosed:
                return "Turned away: park closed";
            case Trigger::turnedAwayNoPath:
                return "Turned away: no path";
            case Trigger::turnedAwayEntranceFee:
                return "Turned away: entrance fee";
            case Trigger::unknown:
            case Trigger::count:
                break;
        }
        return "Unknown";
    }

    void Reset(GameState_t& gameState)
    {
        gameState.guestLeaveReasons = {};
        ClearEvents();
    }

    void Serialise(GameState_t& gameState, DataSerialiser& ds)
    {
        uint32_t version = 1;
        ds << version;
        auto& reasons = gameState.guestLeaveReasons.reasons;
        if (ds.isLoading())
            reasons.clear();
        // This is diagnostic data, so an unreadable chunk is skipped instead of failing the load.
        if (version != 1)
            return;

        uint32_t count = static_cast<uint32_t>(reasons.size());
        ds << count;
        if (count > kMaxEntities)
            return;

        auto readWrite = [&ds](EntityId& guest, Reason& reason) {
            auto trigger = static_cast<uint8_t>(reason.trigger);
            auto cash = static_cast<int64_t>(reason.cash);
            auto cashThreshold = static_cast<int64_t>(reason.cashThreshold);
            ds << guest << reason.peepId << trigger << reason.lowStats << reason.happiness << reason.happinessThreshold
               << reason.energy << reason.energyThreshold << cash << cashThreshold << reason.timeInPark << reason.tick;
            reason.trigger = static_cast<Trigger>(trigger);
            reason.cash = cash;
            reason.cashThreshold = cashThreshold;
        };

        if (ds.isSaving())
        {
            for (auto& [guest, reason] : reasons)
            {
                auto id = guest;
                readWrite(id, reason);
            }
            return;
        }

        for (uint32_t i = 0; i < count; ++i)
        {
            EntityId guest;
            Reason reason;
            readWrite(guest, reason);
            const auto* entity = gameState.entities.tryGetEntity<Guest>(guest);
            if (reason.trigger >= Trigger::count || entity == nullptr || entity->peepId != reason.peepId)
                continue;
            reasons.emplace(guest, reason);
        }
    }

    const std::deque<Event>& GetEvents()
    {
        return _events;
    }

    uint64_t GetLatestSequence()
    {
        return _latestSequence;
    }

    const std::array<uint32_t, static_cast<size_t>(Trigger::count)>& GetTriggerTotals()
    {
        return _triggerTotals;
    }

    uint32_t GetLowStatTotal(uint8_t lowStat)
    {
        for (size_t i = 0; i < _lowStatTotals.size(); ++i)
            if (lowStat == (1 << i))
                return _lowStatTotals[i];
        return 0;
    }

    void ClearEvents()
    {
        _events.clear();
        _triggerTotals = {};
        _lowStatTotals = {};
    }

    bool IsWatching()
    {
        return _watching;
    }

    void SetWatching(bool watching)
    {
        _watching = watching;
    }
} // namespace OpenRCT2::GuestLeaveReason
