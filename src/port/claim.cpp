// Claims: what a building wants round it (CLAIM.BIN), the meter that rises while a claim is unmet, the check that looks
// for suppliers nearby, and the wants list with its window.

#include "game_functions.h"
#include "game_globals.h"
#include "lifetime.h"
#include "render.h"
#include "sdk.h"

#include <cstddef>

namespace mm
{
    // ---- claim data (CLAIM.BIN)

    // Supply list `index` (CLAIM.BIN section C; word offsets from the start of the file).
    GuestPtr<ClaimSupply> Claim_GetSupplies(int index)
    {
        const uint32_t offset = port::load<uint32_t>(globals::claimSupplyOffsets.get() + 4u * static_cast<uint32_t>(index));
        return GuestPtr<ClaimSupply>{globals::claimData.get() + offset * 4u};
    }

    namespace
    {
        // The claim texts (0x1BDA74): two halfword tables of offsets into the texts, the second for codes with bit 15.
        int claimText(uint32_t code)
        {
            const uint32_t texts = globals::claimTexts.get();
            const uint32_t table = texts + 2u * port::load<uint16_t>(texts + ((code & 0x8000u) != 0 ? 2u : 0u));
            return static_cast<int>(texts + port::load<uint16_t>(table + 2u * (code & 0xFFFF7FFFu)));
        }
    }

    int Claim_PickVariant(uint32_t claim) { return claimText(claim); }

    // Claim list `index` (CLAIM.BIN section B) and item group `index` (section D, from 0x8000; 0-ended ids).
    GuestPtr<ClaimEntry> Claim_GetList(int index)
    {
        return GuestPtr<ClaimEntry>{globals::claimData.get() + 4u * port::load<uint32_t>(globals::claimListOffsets.get() + 4u * static_cast<uint32_t>(index))};
    }

    GuestPtr<uint16_t> Claim_GetGroup(uint32_t index)
    {
        return GuestPtr<uint16_t>{globals::claimData.get() + 4u * port::load<uint32_t>(globals::claimGroupOffsets.get() + 4u * (index & 0x7FFFu))};
    }

    // The text of the item of entry `line` of claim list `claim`.
    int Claim_GetLine(int claim, int line)
    {
        return claimText(Claim_GetList(claim)[line].id);
    }

    // Loads DATA\BIN\CLAIM.BIN whole; words 2 to 8 are offsets (in words) of its sections, kept as pointers.
    void Claim_Load()
    {
        port::GuestLocal<GameFile> file;
        File_ctor(file, 0);
        globals::claimData.set(static_cast<uint32_t>(File_LoadWhole(file, GuestPtr<char>{globals::kPathClaimBin},
                                                                    GuestPtr<int32_t>{0u})));
        struct Section
        {
            uint32_t global;
            uint32_t offsetWord;
        };
        const Section sections[] = {
            {globals::claimListOffsets.address, 0x08u}, {globals::claimSupplyOffsets.address, 0x0Cu}, {globals::claimGroupOffsets.address, 0x10u},
            {globals::eventClaimLists.address, 0x14u},  {globals::claimIconSets.address, 0x18u},  {globals::claimIconColours.address, 0x1Cu},
            {globals::claimTexts.address, 0x20u},
        };
        for (const Section &section : sections)
        {
            const uint32_t data = globals::claimData.get();
            port::store<uint32_t>(section.global, data + static_cast<uint32_t>(port::load<int32_t>(data + section.offsetWord)) * 4u);
        }
        File_dtor(file, -1);
    }

    // ---- the claim meter

    // 0 while the meter is at or below the first threshold, 1 up to the second, 2 above it. The two
    // thresholds are the first two halfwords of CLAIM.BIN.
    int ClaimMeter_Level(uint16_t meter)
    {
        const GuestPtr<ClaimThresholds> thresholds = globals::claimThresholds();
        if (meter <= thresholds->low)
            return 0;
        return meter <= thresholds->high ? 1 : 2;
    }

    // Colour of a claim icon at a level: level 0 has a fixed colour; otherwise the icon's colour set picks
    // two entries of the colour table (ids with bit 15 use the sets from 0x40 on).
    void ClaimIcon_GetColor(uint32_t icon, int level, GuestPtr<Vec4> colour)
    {
        if (level == 0)
        {
            *colour = port::load<Vec4>(globals::kClaimIconNoColour);
            return;
        }
        const uint32_t id = (icon & 0x8000u) ? (icon & 0x7FFFu) + 0x40u : icon & 0xFFFFu;
        const uint32_t set = port::load<uint8_t>(globals::claimIconSets.get() + id);
        *colour = port::load<Vec4>(globals::claimIconColours.get() + 16u * static_cast<uint32_t>(level - 1 + static_cast<int>(set) * 2));
    }

    // ---- a building's claims

    // A building's claim icon colour: the plain colour while the claim meter is low, else the claim's icon
    // colour pulsing with the frame counter: level 1 between 0.70 and 1.00 over 60 frames, level 2 between
    // 50/60 and 60/60 over 20 frames (alpha unchanged).
    void BldgClaims_DrawIcon(GuestPtr<BuildingType> btype, GuestPtr<MapObject> obj, GuestPtr<Vec4> colour)
    {
        const int level = ClaimMeter_Level(obj->claimMeter);
        if (level == 0)
        {
            *colour = *GuestPtr<Vec4>{globals::kDefaultColour};
            return;
        }
        ClaimIcon_GetColor(Claim_GetList(btype->claimB)[obj->claimSlot].id, level, colour);
        ps2f scale;
        if (level == 1)
        {
            const int phase = globals::frameCounter.get() % 60;
            scale = fromInt(phase < 31 ? phase + 70 : 130 - phase) / ps2f(100.0f);
        }
        else
        {
            const int phase = globals::frameCounter.get() % 20;
            scale = fromInt(phase < 11 ? phase + 50 : 70 - phase) / ps2f(60.0f);
        }
        colour->x = colour->x * scale;
        colour->y = colour->y * scale;
        colour->z = colour->z * scale;
        colour->w = colour->w;
    }

    namespace
    {
        // Claim meter band: 0 at or below the low threshold, 1 up to the high one, 2 above it.
        int claimBand(uint16_t meter)
        {
            const GuestPtr<ClaimThresholds> limits = globals::claimThresholds();
            if (!(limits->low < meter))
                return 0;
            return meter <= limits->high ? 1 : 2;
        }
    }

    // A building's claim, once per evaluation. While the claim is met (flag 8) or its meter maxed out (0x40) the
    // claim timer runs down; when it runs out a met claim just ends, a maxed one is settled (BldgClaims_Spread: returns 1 and
    // lowers the city's pending approval). Otherwise section C is re-checked while the map asks for it, and with
    // `rise` set the meter climbs: by the step, or by a tenth of the timer once that is ten steps or more. Past the
    // low threshold BldgClaims_WeighNeighbours runs; at 255 the meter maxes out (flag 0x40, the timer set to the hold time). Moving up a
    // band lowers the pending approval (from band 0 only while approval is positive). Slot 0x18 means no claim:
    // BldgClaims_Pick then.
    int BldgClaims_Evaluate(GuestPtr<BuildingType> btype, GuestPtr<CityScene> city, GuestPtr<MapObject> obj, int rise)
    {
        if ((obj->flags & (object_flag::kClaimMet | object_flag::kMeterMaxed)) != 0)
        {
            if (--obj->claimTimer != 0)
                return 0;
            if ((obj->flags & object_flag::kClaimMet) != 0)
            {
                obj->flags &= ~object_flag::kClaimMet;
                obj->claimSlot = kNoClaim;
                return 0;
            }
            BldgClaims_Spread(btype, city, obj);
            obj->flags &= ~object_flag::kMeterMaxed;
            obj->claimSlot = kNoClaim;
            --city->pendingApproval;
            return 1;
        }
        if (city->map->claimRecheck > 0 && obj->claimSlot != kNoClaim)
            BldgClaims_CheckMet(btype, city, obj);
        if (rise == 0)
            return 0;
        if (obj->claimSlot == kNoClaim)
        {
            BldgClaims_Pick(btype, city, obj);
            return 0;
        }
        if ((obj->flags & (object_flag::kClaimMet | object_flag::kInEvent)) != 0)
            return 0;
        const int before = claimBand(obj->claimMeter);
        const uint8_t step = globals::claimThresholds()->step;
        const uint16_t increase = obj->claimTimer < step * 10 ? step : static_cast<uint16_t>(obj->claimTimer / 10);
        obj->claimMeter = static_cast<uint16_t>(obj->claimMeter + increase);
        if (globals::claimThresholds()->low < obj->claimMeter)
            BldgClaims_WeighNeighbours(btype, city, obj);
        if (obj->claimMeter >= 0xFF)
        {
            obj->flags |= object_flag::kMeterMaxed;
            obj->claimTimer = globals::claimThresholds()->holdTime;
            obj->claimMeter = 0xFF;
        }
        const int after = claimBand(obj->claimMeter);
        if (before < after && (before != 0 || city->approval > 0))
            --city->pendingApproval;
        return 0;
    }

    // How a claim stands among the buildings of its items' tile lists (each item of its group, from 0x8000) that
    // overlap the rectangle: what each one supplies of the item is taken off the value (a need, wish 0: 0 as soon as
    // it is met) or added to minus the value (a wish: 0xFF from 0xFF on). The result is never below 0.
    uint32_t BldgClaims_CountNearby(GuestPtr<BuildingType>, GuestPtr<CityScene> city, GuestPtr<ClaimEntry> claim, GuestPtr<TileRect> rect)
    {
        const bool wish = claim->wish != 0;
        int32_t total = wish ? -static_cast<int32_t>(claim->value) : static_cast<int32_t>(claim->value);
        const uint16_t claimed = claim->id;
        GuestPtr<uint16_t> id = GuestPtr<uint16_t>::of(claim->id);
        if (claimed >= 0x8000)
            id = Claim_GetGroup(claimed);
        port::GuestLocal<uint32_t> count;
        do
        {
            GuestPtr<uint16_t> item = Map_GetTileList(city->map, *id, count);
            for (int i = 0; i < static_cast<int32_t>(*count); ++i, ++item)
            {
                const GuestPtr<MapObject> building = Map_GetRecord(city->map, *item);
                const GuestPtr<BuildingType> type = typeOf(building);
                const int x = xOf(building->tile), z = zOf(building->tile), size = type->size;
                if (!(rect->x0 < x + size && x < rect->x1 && rect->z0 < z + size && z < rect->z1))
                    continue;
                GuestPtr<ClaimSupply> supply = Claim_GetSupplies(type->claimC);
                while (supply->id != *id)
                    ++supply;
                if (!wish)
                {
                    total -= supply->value;
                    if (total < 1)
                        return 0;
                }
                else
                {
                    total += supply->value;
                    if (total > 0xFE)
                        return 0xFF;
                }
            }
            if (claimed < 0x8000)
                break;
            ++id;
        } while (*id != 0);
        return total < 0 ? 0u : static_cast<uint32_t>(total);
    }

    // Picks the building's claim: each claim of its type's list weighs its value among the nearby buildings
    // (mm_BldgClaims_CountNearby over the footprint widened by the claim's reach), or for id 0x32 its value while
    // the building has no entrance (0x4000). One is drawn by weight: it becomes the claim slot, its weight the
    // claim timer, and a need not at its starting value marks the building (flag 2).
    void BldgClaims_Pick(GuestPtr<BuildingType> btype, GuestPtr<CityScene> city, GuestPtr<MapObject> obj)
    {
        port::GuestFrame<0x40> frame;
        const uint32_t sp = frame.ptr().address;
        const GuestPtr<uint8_t> weights{sp};
        const GuestPtr<TileRect> rect{sp + 0x30u};
        const GuestPtr<ClaimEntry> claims = Claim_GetList(btype->claimB);
        const int x0 = xOf(obj->tile), z0 = zOf(obj->tile), x1 = x0 + btype->size, z1 = z0 + btype->size;
        int sum = 0;
        uint32_t k = 0;
        for (GuestPtr<ClaimEntry> entry = claims; entry->id != 0; ++entry, ++k)
        {
            if (entry->id == 0x32)
                weights[k] = obj->entranceTile == kNoTile ? static_cast<uint8_t>(entry->value) : 0;
            else
            {
                const int reach = entry->reach;
                rect->x0 = x0 - reach;
                rect->z0 = z0 - reach;
                rect->x1 = x1 + reach;
                rect->z1 = z1 + reach;
                weights[k] = static_cast<uint8_t>(BldgClaims_CountNearby(btype, city, entry, rect));
            }
            sum += weights[k];
        }
        if (sum == 0)
            return;
        int draw = static_cast<int32_t>(Random_Next()) % sum;
        uint8_t slot = 0;
        while ((draw -= weights[slot]) >= 0)
            ++slot;
        obj->claimSlot = slot;
        obj->claimTimer = weights[slot];
        const GuestPtr<ClaimEntry> chosen = claims + slot;
        if (chosen->wish == 0 && obj->claimTimer != chosen->value)
            obj->flags |= object_flag::kNeedPartlyMet;
    }

    // The building's claim spreads to its neighbours: over a 13 x 13 grid of every other tile around its middle
    // (weights at 0x1B8060), each building (type flag 8) met first there, and every object stacked on its tile,
    // whose own claim is the same (flag byte and id), above the low threshold, not in slot 0x18 and not maxed,
    // has its meter raised by weight x spread step; at 0xFF it is maxed (flag 0x40, hold time). A claim rising a
    // band costs a point of pending approval. Stops at the map's far rows.
    void BldgClaims_Spread(GuestPtr<BuildingType> btype, GuestPtr<CityScene> city, GuestPtr<MapObject> obj)
    {
        port::GuestFrame<0x180> frame;
        const GuestPtr<uint16_t> seen{frame.ptr().address + 0x20u};
        int seenCount = 0;
        const GuestPtr<ClaimThresholds> limits = globals::claimThresholds();
        const GuestPtr<ClaimEntry> claim = Claim_GetList(btype->claimB) + obj->claimSlot;
        const uint16_t tile = obj->tile;
        const int half = btype->size >> 1;
        uint32_t weight = globals::kClaimWeights;
        for (int dz = -12; dz <= 12; dz += 2)
        {
            const int z = (tile >> 7) + half + dz;
            if (z < 0)
            {
                weight += 13u;
                continue;
            }
            if (z > 0x7F)
                return;
            for (int dx = -12; dx < 13; dx += 2, ++weight)
            {
                const int x = (tile & 0x7F) + half + dx;
                if (x < 0)
                    continue;
                if (x > 0x7F)
                {
                    weight += static_cast<uint32_t>((12 - dx) / 2 + 1);
                    break;
                }
                if (port::load<uint8_t>(weight) == 0)
                    continue;
                GuestPtr<MapObject> other = Map_GetTileObject(city->map, x, z);
                if ((typeOf(other)->flags & type_flag::kFamilyMovesIn) == 0)
                    continue;
                bool already = false;
                for (int i = 0; i < seenCount; ++i)
                    if (other->id == seen[i])
                        already = true;
                if (already)
                    continue;
                seen[seenCount++] = other->id;
                for (;;)
                {
                    if (other->claimSlot != kNoClaim && limits->low < other->claimMeter && (other->flags & object_flag::kMeterMaxed) == 0)
                    {
                        const GuestPtr<BuildingType> type = typeOf(other);
                        const GuestPtr<ClaimEntry> theirs = Claim_GetList(type->claimB) + other->claimSlot;
                        if (theirs->id == claim->id && theirs->wish == claim->wish)
                        {
                            const int before = claimBand(other->claimMeter);
                            other->claimMeter = static_cast<uint16_t>(other->claimMeter + port::load<uint8_t>(weight) * limits->spreadStep);
                            if (other->claimMeter > 0xFE)
                            {
                                other->flags |= object_flag::kMeterMaxed;
                                other->claimTimer = limits->holdTime;
                                other->claimMeter = 0xFF;
                            }
                            if (before < claimBand(other->claimMeter))
                                city->pendingApproval = city->pendingApproval - 1;
                        }
                    }
                    if (other->nextOnTile == kNoObject)
                        break;
                    other = Map_GetRecord(city->map, other->nextOnTile);
                }
            }
        }
    }

    namespace
    {
        // A claim's value now: for id 0x32 its value while the building has no entrance, else its value among the
        // nearby buildings (the footprint widened by the claim's reach; the rectangle in `rect`).
        uint32_t claimValue(GuestPtr<BuildingType> btype, GuestPtr<CityScene> city, GuestPtr<MapObject> obj, GuestPtr<ClaimEntry> entry, GuestPtr<TileRect> rect)
        {
            if (entry->id == 0x32)
                return obj->entranceTile == kNoTile ? entry->value : 0u;
            const int reach = entry->reach;
            const int x = xOf(obj->tile), z = zOf(obj->tile);
            rect->x0 = x - reach;
            rect->z0 = z - reach;
            rect->x1 = x + btype->size + reach;
            rect->z1 = z + btype->size + reach;
            return BldgClaims_CountNearby(btype, city, entry, rect);
        }

        // A claim is met: the building is marked (8, claim timer 100), the approval gains 3 and the payday score a
        // point, the meter clears, the variant's low byte becomes 1, with a sound and a minimap mark.
        void claimMet(GuestPtr<BuildingType> btype, GuestPtr<CityScene> city, GuestPtr<MapObject> obj)
        {
            obj->flags |= object_flag::kClaimMet;
            obj->claimTimer = 100;
            CityScene_AddApproval(city, 3);
            obj->claimMeter = 0;
            city->paydayScore = city->paydayScore + 1;
            obj->variant = 1; // starts the count shown with the claim met
            Se_RequestForObject(obj->tile, 3, 0x1B, 0, 1, 0x28);
            Minimap_Plot(city->minimap, obj->tile, btype->size, 5, 0);
        }
    }

    // Re-checks the building's claim: below its timer value, a claim above the low threshold is met when nothing is
    // missing any more, or (a claim of need not yet marked) is marked as met with flag 2; otherwise the timer takes
    // the value. Below the threshold the claim is dropped (slot 0x18). Above the timer value the timer follows,
    // and a marked claim back at its start value loses flag 2.
    void BldgClaims_CheckMet(GuestPtr<BuildingType> btype, GuestPtr<CityScene> city, GuestPtr<MapObject> obj)
    {
        struct Locals
        {
            uint8_t gap_00[0x10];
            TileRect nearby;           // +0x10 the footprint widened by the claim's reach
        };
        static_assert(offsetof(Locals, nearby) == 0x10 && sizeof(Locals) == 0x20);
        port::GuestFrameOf<Locals> frame;
        const GuestPtr<ClaimEntry> claim = Claim_GetList(btype->claimB) + obj->claimSlot;
        const int value = static_cast<int>(claimValue(btype, city, obj, claim, frame.at(&Locals::nearby)));
        const int timer = obj->claimTimer;
        if (value < timer)
        {
            if (!(globals::claimThresholds()->low < obj->claimMeter))
            {
                obj->claimMeter = 0;
                obj->claimSlot = kNoClaim;
            }
            else if (value == 0)
            {
                claimMet(btype, city, obj);
                obj->flags &= ~object_flag::kNeedPartlyMet;
            }
            else if (claim->wish == 0 && (obj->flags & object_flag::kNeedPartlyMet) == 0)
            {
                obj->flags |= object_flag::kNeedPartlyMet;
                claimMet(btype, city, obj);
            }
            else
                obj->claimTimer = static_cast<uint8_t>(value);
        }
        else if (timer < value)
        {
            obj->claimTimer = static_cast<uint8_t>(value);
            if ((obj->flags & object_flag::kNeedPartlyMet) != 0 && value == claim->value)
                obj->flags &= ~object_flag::kNeedPartlyMet;
        }
    }

    // Weighs the building's claims against its neighbours': the table at 0x1F4B90 (0x300 bytes; per claim id, ids
    // from 0x8000 as 0x40 on, a need and a wish slot of four bytes: present, summed weights, weighted meters)
    // marks the claims the building has a value for, then the neighbours over the weighted 13 x 13 grid (as in
    // mm_BldgClaims_Spread, stopping once a slot's weights pass 200) add their meters to the slots of their claims.
    // The heaviest slot wins: when it is the building's own claim the meter moves towards the neighbours' average
    // by half a step (the threshold step, or a tenth of a larger claim timer); otherwise, with the meter at most
    // the high threshold and its share (meter x switch factor) below the slot's weighted meters, the building
    // takes that claim.
    void BldgClaims_WeighNeighbours(GuestPtr<BuildingType> btype, GuestPtr<CityScene> city, GuestPtr<MapObject> obj)
    {
        port::GuestFrame<0x1C0> frame;
        const uint32_t sp = frame.ptr().address;
        const GuestPtr<uint8_t> weights{sp + 0x20u};
        const GuestPtr<TileRect> rect{sp + 0x50u};
        const GuestPtr<uint16_t> seen{sp + 0x60u};
        const GuestPtr<ClaimThresholds> limits = globals::claimThresholds();
        // The tally of a claim: two per item (need, wish), the groups from 0x40.
        const auto slotOf = [](GuestPtr<ClaimEntry> entry) {
            uint32_t id = entry->id;
            if (id >= 0x8000)
                id -= 0x7FC0;
            return GuestPtr<ClaimTally>{globals::kClaimTallies + 4u * entry->wish + 8u * id};
        };
        sdk::memset(globals::kClaimTallies, 0, 0x300);
        const GuestPtr<ClaimEntry> claims = Claim_GetList(btype->claimB);
        uint32_t k = 0;
        for (GuestPtr<ClaimEntry> entry = claims; entry->id != 0; ++entry, ++k)
        {
            weights[k] = static_cast<uint8_t>(claimValue(btype, city, obj, entry, rect));
            if (weights[k] != 0)
                slotOf(entry)->own = 1;
        }
        int seenCount = 0;
        const uint16_t tile = obj->tile;
        const int half = btype->size >> 1;
        uint32_t weight = globals::kClaimWeights;
        bool full = false;
        for (int dz = -12; dz <= 12 && !full; dz += 2)
        {
            const int z = (tile >> 7) + half + dz;
            if (z < 0)
            {
                weight += 13u;
                continue;
            }
            if (z > 0x7F)
                break;
            for (int dx = -12; dx < 13 && !full; dx += 2, ++weight)
            {
                const int x = (tile & 0x7F) + half + dx;
                if (x < 0)
                    continue;
                if (x > 0x7F)
                {
                    weight += static_cast<uint32_t>((12 - dx) / 2 + 1);
                    break;
                }
                if (port::load<uint8_t>(weight) == 0)
                    continue;
                GuestPtr<MapObject> other = Map_GetTileObject(city->map, x, z);
                if ((typeOf(other)->flags & type_flag::kFamilyMovesIn) == 0)
                    continue;
                bool already = false;
                for (int i = 0; i < seenCount; ++i)
                    if (other->id == seen[i])
                        already = true;
                if (already)
                    continue;
                seen[seenCount++] = other->id;
                for (;;)
                {
                    if (other->id != obj->id && other->claimSlot != kNoClaim && limits->low < other->claimMeter)
                    {
                        const GuestPtr<BuildingType> type = typeOf(other);
                        const GuestPtr<ClaimTally> slot = slotOf(Claim_GetList(type->claimB) + other->claimSlot);
                        if (slot->own != 0)
                        {
                            slot->meters = static_cast<uint16_t>(slot->meters + other->claimMeter * port::load<uint8_t>(weight));
                            slot->weight = static_cast<uint8_t>(slot->weight + port::load<uint8_t>(weight));
                            if (slot->weight > 200)
                            {
                                full = true;
                                break;
                            }
                        }
                    }
                    if (other->nextOnTile == kNoObject)
                        break;
                    other = Map_GetRecord(city->map, other->nextOnTile);
                }
                if (full)
                    break;
            }
        }
        uint32_t bestId = 0, bestFlag = 0, bestMeters = 0, bestWeights = 0;
        for (uint32_t i = 0; i < 0xC0u; ++i)
        {
            const GuestPtr<ClaimTally> slot = GuestPtr<ClaimTally>{globals::kClaimTallies} + static_cast<int32_t>(i);
            if (slot->own == 0 || !(bestMeters < slot->meters))
                continue;
            bestId = i >> 1;
            bestFlag = i & 1u;
            bestWeights = slot->weight;
            bestMeters = slot->meters;
        }
        if (bestWeights == 0)
            return;
        if (static_cast<int32_t>(bestId) > 0x3F)
            bestId += 0x7FC0;
        const GuestPtr<ClaimEntry> own = claims + obj->claimSlot;
        if (bestId == own->id && bestFlag == own->wish)
        {
            const uint32_t average = bestMeters / bestWeights;
            uint32_t step = limits->step;
            if (!(static_cast<uint32_t>(obj->claimTimer) < step * 10u))
                step = obj->claimTimer / 10u;
            const uint32_t meter = obj->claimMeter;
            const auto halfStep = static_cast<uint16_t>(static_cast<int32_t>(step) >> 1);
            if (!(average < meter * 2u) || !(static_cast<int32_t>(average - (step >> 1)) < static_cast<int32_t>(meter)))
                obj->claimMeter = static_cast<uint16_t>(obj->claimMeter + halfStep);
            else if (average + step < meter)
                obj->claimMeter = static_cast<uint16_t>(obj->claimMeter - halfStep);
            return;
        }
        if (!(obj->claimMeter <= limits->high) || !(static_cast<uint32_t>(obj->claimMeter) * limits->switchFactor < bestMeters))
            return;
        int index = 0;
        for (GuestPtr<ClaimEntry> entry = claims; entry->id != 0; ++entry, ++index)
        {
            if (entry->id != bestId || entry->wish != bestFlag)
                continue;
            obj->claimSlot = static_cast<uint8_t>(index);
            obj->claimTimer = weights[index];
            if (entry->wish == 0 && obj->claimTimer != entry->value)
                obj->flags |= object_flag::kNeedPartlyMet;
            else
                obj->flags &= ~object_flag::kNeedPartlyMet;
            return;
        }
    }

    // ---- the wants list: up to 64 index entries over a data area of 256 words. A want takes four
    // words; an event hold takes one, with the holding event's id (EventType.id) in the index entry's held field.

    GuestPtr<WantsWin> Wants_ctor(GuestPtr<WantsWin> wants)
    {
        wants->count = 0;
        wants->wordsUsed = 0;
        return wants;
    }

    // How a want stands: 2 when it no longer holds (the family left, the building's claim changed, or its
    // meter is not above the low threshold), 1 when the building has flag 0x48 (the claim is met), 3 when the
    // meter is above the high threshold and the family has not phoned yet, else 0.
    int Wants_CheckEntry(GuestPtr<WantsWin>, GuestPtr<CityScene> city, GuestPtr<uint16_t> entry)
    {
        const GuestPtr<Want> want{entry.address};
        if (Family_InCity(want->family) == 0)
            return 2;
        const GuestPtr<MapObject> obj = Map_GetRecord(city->map, want->object);
        if (obj->claimSlot != want->claimSlot)
            return 2;
        if ((obj->flags & (object_flag::kClaimMet | object_flag::kMeterMaxed)) != 0)
            return 1;
        const int meter = obj->claimMeter;
        const GuestPtr<ClaimThresholds> thresholds = globals::claimThresholds();
        if (!(thresholds->low < meter))
            return 2;
        if (want->called != 0)
            return 0;
        return thresholds->high < meter ? 3 : 0;
    }

    // Every 121st call, checks each want not held (mm_Wants_CheckEntry): one that no longer holds is removed,
    // a met one is removed once its family gets a phone call queued, and for a pressing one the family phones
    // (once). Removing closes the gap in the data area (four words) and in the index, whose later offsets move
    // down by four.
    void Wants_Prune(GuestPtr<WantsWin> wants, GuestPtr<CityScene> city)
    {
        if (globals::wantsPruneStarted.get() == 0)
        {
            globals::wantsPruneTimer.set(0);
            globals::wantsPruneStarted.set(1);
        }
        globals::wantsPruneTimer.set(globals::wantsPruneTimer.get() + 1);
        if (globals::wantsPruneTimer.get() < 121)
            return;
        globals::wantsPruneTimer.set(0);
        const auto remove = [&](int i) {
            for (int k = wants->index[i].offset; k + 4 < 0x100; ++k)
                wants->data[k] = wants->data[k + 4];
            wants->wordsUsed = static_cast<uint16_t>(wants->wordsUsed - 4);
            for (int k = i; k + 1 < 64; ++k)
            {
                wants->index[k] = wants->index[k + 1];
                if (wants->index[k].offset != 0)
                    wants->index[k].offset = static_cast<uint16_t>(wants->index[k].offset - 4);
            }
            wants->count = static_cast<uint16_t>(wants->count - 1);
        };
        for (int i = 0; i < wants->count; ++i)
        {
            if (wants->index[i].held != 0)
                continue;
            const GuestPtr<Want> want = (wants.field(&WantsWin::data) + wants->index[i].offset).as<Want>();
            const int state = Wants_CheckEntry(wants, city, GuestPtr<uint16_t>{want.address});
            const auto phone = [&] { return PhoneCall_Post(city->phoneCalls, want->person, want->family, want->member, 0) != 0; };
            if (state == 2)
                remove(i--);
            else if (state == 1)
            {
                if (phone())
                    remove(i--);
            }
            else if (state == 3 && phone())
                want->called = 1;
        }
    }

    // Room for an entry of `words` words.
    int Wants_HasRoom(GuestPtr<WantsWin> wants, int words)
    {
        if (wants->count >= 64)
            return 0;
        return 256 - wants->wordsUsed < words ? 0 : 1;
    }

    // An event's hold (event `eventId`, EventType.id): a one-word entry with `value`, the hold's number (0 on).
    int Wants_AddEventHold(GuestPtr<WantsWin> wants, uint16_t eventId, int value)
    {
        if (wants->count >= 64 || 256 - wants->wordsUsed <= 0)
            return 0;
        wants->index[wants->count].offset = wants->wordsUsed;
        wants->index[wants->count].held = eventId;
        wants->data[wants->wordsUsed] = static_cast<uint32_t>(value);
        wants->count = static_cast<uint16_t>(wants->count + 1);
        wants->wordsUsed = static_cast<uint16_t>(wants->wordsUsed + 1);
        return 1;
    }

    // Removes the holds of the event `eventId` with the value. As in the original, the entry that moves into a
    // removed one's place is skipped, and the later entries' offsets go down by one (those at 0 stay).
    void Wants_RemoveEventHold(GuestPtr<WantsWin> wants, uint16_t eventId, int value)
    {
        for (int i = 0; i < wants->count; ++i)
        {
            if (wants->index[i].held != eventId)
                continue;
            const uint32_t offset = wants->index[i].offset;
            if (wants->data[offset] != static_cast<uint32_t>(value))
                continue;
            for (uint32_t j = offset; j + 1 < 256; ++j)
                wants->data[j] = wants->data[j + 1];
            wants->wordsUsed = static_cast<uint16_t>(wants->wordsUsed - 1);
            for (int k = i; k + 1 < 64; ++k)
            {
                port::store<uint32_t>(wants.address + 4u + 4u * static_cast<uint32_t>(k),
                                      port::load<uint32_t>(wants.address + 8u + 4u * static_cast<uint32_t>(k)));
                if (wants->index[k].offset != 0)
                    wants->index[k].offset = static_cast<uint16_t>(wants->index[k].offset - 1);
            }
            wants->count = static_cast<uint16_t>(wants->count - 1);
        }
    }

    // The want of a person for the claim of their home. It counts as phoned about already when the claim
    // meter is above the high threshold.
    int Wants_AddForPerson(GuestPtr<WantsWin> wants, GuestPtr<CityScene> city, GuestPtr<MapPerson> person, int claimSlot)
    {
        if (Wants_HasRoom(wants, 4) == 0)
            return 0;
        const GuestPtr<Want> want = (wants.field(&WantsWin::data) + wants->wordsUsed).as<Want>();
        want->person = person->index;
        want->object = person->home;
        want->family = person->family;
        want->member = person->member;
        want->claimSlot = static_cast<uint32_t>(claimSlot);
        const GuestPtr<MapObject> obj = Map_GetRecord(city->map, want->object);
        want->called = globals::claimThresholds()->high < obj->claimMeter ? 1 : 0;
        wants->index[wants->count].offset = wants->wordsUsed;
        wants->index[wants->count].held = 0;
        wants->count = static_cast<uint16_t>(wants->count + 1);
        wants->wordsUsed = static_cast<uint16_t>(wants->wordsUsed + 4);
        return 1;
    }

    // The next want (from *iterator on, which it advances) that still holds or is pressing: its claim slot,
    // building and person. Event holds are passed over. 0 when there is none left.
    int Wants_Find(GuestPtr<WantsWin> wants, GuestPtr<CityScene> city, GuestPtr<uint32_t> claimSlot, GuestPtr<uint32_t> object,
                   GuestPtr<uint32_t> person, GuestPtr<int32_t> iterator)
    {
        for (;;)
        {
            const int32_t i = *iterator;
            if (!(i < wants->count))
                return 0;
            *iterator = i + 1;
            if (wants->index[i].held != 0)
                continue;
            const GuestPtr<Want> want = (wants.field(&WantsWin::data) + wants->index[i].offset).as<Want>();
            const int state = Wants_CheckEntry(wants, city, GuestPtr<uint16_t>{want.address});
            if (state == 0 || state == 3)
            {
                *claimSlot = want->claimSlot;
                *object = want->object;
                *person = want->person;
                return 1;
            }
        }
    }

    void Wants_SaveState(GuestPtr<WantsWin> wants, GuestPtr<McManager> mc) { SaveFile_Write(mc, static_cast<int>(wants.address), 0x504); }

    void Wants_LoadState(GuestPtr<WantsWin> wants, GuestPtr<McManager> mc) { SaveFile_Read(mc, static_cast<int>(wants.address), 0x504); }

    // ---- the wants window

    namespace
    {
        // WantsWin.state
        enum : int32_t
        {
            kShut = 0,
            kOpening = 1,
            kReading = 2,
            kTurningPage = 3,
            kClosing = 4,
        };
    }

    // The wants window: the list, its model (from 0x1F3B04) placed at 0x1B0900, and cleared state.
    GuestPtr<WantsWin> WantsWin_ctor(GuestPtr<WantsWin> wants)
    {
        Wants_ctor(wants);
        wants->model = globals::wantsModel.get();
        wants->state = kShut;
        wants->matrix = GuestPtr<Vec4>::of(wants->model->matrix[0]);
        const GuestPtr<Vec4> place{globals::kWantsWinClosed};
        wants->matrix[3].x = place->x;
        wants->matrix[3].y = place->y;
        wants->matrix[3].z = place->z;
        wants->animTime = 0.0f;
        for (GuestPtr<TextBox> &text : wants->texts)
            text = GuestPtr<TextBox>{0u};
        wants->page = 0;
        wants->pageCount = 10;
        wants->textsShown = 0;
        return wants;
    }

    // The text of line `index` of the wants list into `out`: a want an event holds gets its line from that event's wants
    // script (mm_Words_LoadForWants); otherwise the want's family member and what is wanted (the claim line of the family's
    // home type for the want's claim slot) are written as "%s %s ..." from the format at 0x1B73B0.
    void WantsWin_FormatLine(GuestPtr<WantsWin> wants, GuestPtr<CityScene> city, int index, GuestPtr<char> out)
    {
        const GuestPtr<WantsIndex> entry = GuestPtr<WantsIndex>::of(wants->index[0]) + index;
        const GuestPtr<Want> want{(GuestPtr<uint32_t>::of(wants->data[0]) + entry->offset).address};
        if (entry->held != 0)
        {
            Words_LoadForWants(city, static_cast<int16_t>(entry->held), port::load<int32_t>(want.address), out); // its first word
            return;
        }
        const GuestPtr<Family> family = Family_Get(want->family, 0);
        const int claimLine = Claim_GetLine(globals::buildingType(family->homeType)->claimB, static_cast<int32_t>(want->claimSlot));
        const GuestPtr<FamilyMember> member = GuestPtr<FamilyMember>::of(family->members[0]) + want->member;
        sdk::sprintf(out.address, globals::kWantsTextLine, GuestPtr<char>::of(member->givenName[0]).address,
                     GuestPtr<char>::of(member->surname[0]).address, claimLine);
    }

    // The residents' wants window (the notebook) for one frame. While the city walks the wants are pruned (Wants_Prune) and that is
    // all. Opening takes the HUD and the applicants panel off, slides the window model's matrix in over 10 frames, plays the model,
    // and after 25 frames makes the four text boxes (two lines of the wants page, two page numbers) and fills them. Triangle or
    // Cross closes it, left and right turn the page: the time moves by 6 a frame, and when its whole part is 60 the page moves and
    // the four boxes are refilled. Closing plays the model back, slides the matrix back, gives the HUD and the panel back and pops
    // the city mode. textsShown is set while the window waits for input.
    void WantsWin_Update(GuestPtr<WantsWin> wants, GuestPtr<CityScene> city)
    {
        struct Locals
        {
            uint8_t gap_00[0x40];
            char opened[0x100];        // +0x40 the page's texts as the window opens
            char forward[0x100];       // +0x140 after turning forward
            char back[0x100];          // +0x240 after turning back
        };
        static_assert(offsetof(Locals, opened) == 0x40 && offsetof(Locals, forward) == 0x140 && offsetof(Locals, back) == 0x240 &&
                      sizeof(Locals) == 0x340);
        port::GuestFrameOf<Locals> frame;
        const auto box = [wants](int i) { return wants->texts[i]; };
        const auto model = [wants]() { return wants->model; };
        if (CityScene_GetMode(city) != 8)
        {
            Wants_Prune(wants, city);
            return;
        }
        // The window model's matrix moved along the path between the two points at 0x1B08F0 and 0x1B0900 (the time over ten).
        const auto slide = [&](ps2f time) {
            const ps2f t = time / ps2f(10.0f);
            const ps2f rest = ps2f(1.0f) - t;
            const GuestPtr<Vec4> to{globals::kWantsWinOpen}, from{globals::kWantsWinClosed};
            wants->matrix[3].x = rest * from->x + t * to->x;
            wants->matrix[3].y = rest * from->y + t * to->y;
            wants->matrix[3].z = rest * from->z + t * to->z;
        };
        // The page's lines and numbers: the two wants lines in texts[0] and texts[1] (after emptying them) and the two page numbers.
        const auto fillPage = [&](GuestPtr<char> buffer) {
            TextBox_SetText(box(0), GuestPtr<char>{globals::kWantsEmptyText}, 0);
            TextBox_SetText(box(1), GuestPtr<char>{globals::kWantsEmptyText}, 0);
            const int32_t first = wants->page << 1;
            Text_FormatPadded(buffer, first + 1, 4);
            TextBox_SetText(box(2), buffer, 0);
            Text_FormatPadded(buffer, (wants->page << 1) + 2, 4);
            TextBox_SetText(box(3), buffer, 0);
            if (first < wants->count)
            {
                WantsWin_FormatLine(wants, city, first, buffer);
                TextBox_SetText(box(0), buffer, 0);
            }
            if (first + 1 < wants->count)
            {
                WantsWin_FormatLine(wants, city, first + 1, buffer);
                TextBox_SetText(box(1), buffer, 0);
            }
        };
        const auto applicantsEnabled = [city](uint8_t value) { city->applicants->enabled = value; };
        switch (wants->state)
        {
        case kShut:
            wants->animTime = 0.0f;
            wants->state = kOpening;
            wants->textsShown = 0;
            city->hudVisible[1] = 0;
            city->hudVisible[2] = 0;
            applicantsEnabled(0);
            Sound_PlaySe(se::kOpen, 0, 0x3C, 0.0f, 0.0f);
            return;
        case kOpening:
        {
            const ps2f time = wants->animTime + ps2f(1.0f);
            wants->animTime = time;
            if (time <= ps2f(10.0f))
            {
                slide(time);
                wants->textsShown = 0;
                return;
            }
            A3D_Animate(model(), 0, ps2f(8.0f) * (time - ps2f(10.0f)));
            if (!(wants->animTime < ps2f(25.0f)))
            {
                wants->state = kReading;
                wants->texts[0] = GuestPtr<TextBox>{lifetime::newTextBox(8, 0xA, -2)};
                TextBox_SetPos(box(0), 0x7240, 0x7DE0, -0x100000);
                TextBox_SetCharSize(box(0), 0, 0, 0xB0, 0);
                wants->texts[1] = GuestPtr<TextBox>{lifetime::newTextBox(8, 0xA, -2)};
                TextBox_SetPos(box(1), 0x8260, 0x7DE0, -0x100000);
                TextBox_SetCharSize(box(1), 0, 0, 0xB0, 0);
                wants->texts[2] = GuestPtr<TextBox>{lifetime::newTextBox(4, 1, -2)};
                TextBox_SetPos(box(2), 0x7600, 0x8440, -0x100000);
                TextBox_SetCharSize(box(2), 0, 0x90, 0, 0xA0);
                wants->texts[3] = GuestPtr<TextBox>{lifetime::newTextBox(4, 1, -2)};
                TextBox_SetPos(box(3), 0x8540, 0x8440, -0x100000);
                TextBox_SetCharSize(box(3), 0, 0x90, 0, 0xA0);
                fillPage(frame.at(&Locals::opened));
            }
            wants->textsShown = 0;
            return;
        }
        case kReading:
        {
            if ((Pad_Pressed(0) & pad::kTriangle) != 0u || (Pad_Pressed(0) & pad::kCross) != 0u)
            {
                wants->state = kClosing;
                wants->animTime = 25.0f;
                if (box(1))
                {
                    TextBox_dtor(box(1), 1);
                    wants->texts[1] = GuestPtr<TextBox>{0u};
                }
                if (box(0))
                {
                    TextBox_dtor(box(0), 1);
                    wants->texts[0] = GuestPtr<TextBox>{0u};
                }
                Sound_PlaySe(se::kClose, 0, 0x3C, 0.0f, 0.0f);
            }
            else if ((Pad_Held(0) & pad::kLeft) != 0u)
            {
                if (wants->page > 0)
                {
                    wants->state = kTurningPage;
                    wants->turnBack = 1;
                    wants->animTime = 120.0f;
                }
            }
            else if ((Pad_Held(0) & pad::kRight) != 0u)
            {
                if (wants->page < wants->pageCount - 1)
                {
                    wants->state = kTurningPage;
                    wants->turnBack = 0;
                    wants->animTime = 0.0f;
                }
            }
            wants->textsShown = 1;
            return;
        }
        case kTurningPage:
        {
            const bool back = wants->turnBack != 0;
            const ps2f time = back ? wants->animTime - ps2f(6.0f) : wants->animTime + ps2f(6.0f);
            wants->animTime = time;
            if (sdk::fptosi(time) == 60)
            {
                wants->page = wants->page + (back ? -1 : 1);
                fillPage(back ? frame.at(&Locals::back) : frame.at(&Locals::forward));
                Sound_PlaySe(se::kTurnPage, 0, 0x3C, 0.0f, 0.0f);
            }
            A3D_Animate(model(), 0, ps2f(120.0f) + wants->animTime);
            if (back)
            {
                if (wants->animTime <= ps2f(0.0f))
                {
                    wants->animTime = 0.0f;
                    wants->state = kReading;
                }
            }
            else if (!(wants->animTime <= ps2f(120.0f)))
            {
                wants->animTime = 0.0f;
                wants->state = kReading;
            }
            wants->textsShown = 0;
            return;
        }
        case kClosing:
        {
            const ps2f time = wants->animTime - ps2f(1.0f);
            wants->animTime = time;
            if (!(time < ps2f(10.0f)))
            {
                A3D_Animate(model(), 0, ps2f(4.0f) * (time - ps2f(10.0f)));
                wants->textsShown = 0;
                return;
            }
            slide(time);
            if (wants->animTime <= ps2f(0.0f))
            {
                wants->state = kShut;
                city->hudVisible[1] = 1;
                city->hudVisible[2] = 1;
                applicantsEnabled(1);
                CityScene_PopMode(city);
            }
            wants->textsShown = 0;
            return;
        }
        default:
            return;
        }
    }

    // The window model, and while shown (textsShown) its four text boxes.
    void WantsWin_Draw(GuestPtr<WantsWin> wants)
    {
        A3DObject_Draw(wants->model);
        if (wants->textsShown == 0)
            return;
        for (int i = 0; i < 4; ++i)
            if (const GuestPtr<TextBox> text = wants->texts[i])
                TextBox_Draw(text);
    }

    GuestPtr<WantsWin> WantsWin_dtor(GuestPtr<WantsWin> wants, int16_t deleteFlag)
    {
        if (wants)
        {
            for (uint32_t offset = 0x508u; offset <= 0x514u; offset += 4u)
                lifetime::deleteTextBox(wants.address + offset);
            if (0 < deleteFlag)
                sdk::operator_delete(wants.address);
        }
        return wants;
    }

    PORT_FN(Claim_GetSupplies);
    PORT_FN(Claim_PickVariant);
    PORT_FN(Claim_GetList);
    PORT_FN(Claim_GetGroup);
    PORT_FN(Claim_GetLine);
    PORT_FN(Claim_Load);
    PORT_FN(ClaimMeter_Level);
    PORT_FN(ClaimIcon_GetColor);
    PORT_FN(BldgClaims_DrawIcon);
    PORT_FN(BldgClaims_Evaluate);
    PORT_FN(BldgClaims_CountNearby);
    PORT_FN(BldgClaims_Pick);
    PORT_FN(BldgClaims_Spread);
    PORT_FN(BldgClaims_CheckMet);
    PORT_FN(BldgClaims_WeighNeighbours);
    PORT_FN(Wants_ctor);
    PORT_FN(Wants_CheckEntry);
    PORT_FN(Wants_Prune);
    PORT_FN(Wants_HasRoom);
    PORT_FN(Wants_AddEventHold);
    PORT_FN(Wants_RemoveEventHold);
    PORT_FN(Wants_AddForPerson);
    PORT_FN(Wants_Find);
    PORT_FN(Wants_SaveState);
    PORT_FN(Wants_LoadState);
    PORT_FN(WantsWin_ctor);
    PORT_FN(WantsWin_FormatLine);
    PORT_FN(WantsWin_Update);
    PORT_FN(WantsWin_Draw);
    PORT_FN(WantsWin_dtor);
}
