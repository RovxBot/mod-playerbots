# Raid reward progression

The optional AutoConvertTierTokens setting enables one shared catalogue, not a
per-raid list. It is built on demand from creature vendor inventories, extended
cost records, item templates and item-delivery quests. It indexes the inputs
to eligible equipment rewards and evaluates the actual class/spec, slot, owned
equipment and costs. The ordinary vendor and quest handlers remain the authority
for purchases and turn-ins.

## Coverage and audit scope

| Progression | Reward structure handled |
| --- | --- |
| Vanilla (MC, BWL, ZG, AQ20/40, Naxxramas-era quest rewards where present) | Direct loot; delivery quests with class tokens, reputation and additional materials; fixed or chosen equipment rewards |
| TBC (Karazhan through Sunwell) | Direct loot; class-shared tier tokens, multiple turn-ins and vendor costs |
| WotLK T7/T8 (Naxxramas, Obsidian Sanctum, Eye of Eternity, Ulduar, Vault) | Direct gear, class tokens, extended-cost exchanges and emblem alternatives |
| ToC/TotGC T9 | Trophy plus emblems, shared multi-slot rewards, heroic tokens |
| ICC T10 | Emblem base gear, normal marks plus base armor, heroic marks plus intermediate armor; choose among slots and eligible sets |
| Onyxia, Ruby Sanctum and other direct-drop encounters | Ordinary equipment selection with set-aware marginal scoring; no invented token scheme |

This is a structure audit and synthetic fixture coverage, not a validated
enumeration of every live vendor/quest record. Availability is determined by the
realm database. Only creature turn-ins and pure delivery quests are automatically
redeemed by this adapter; mixed-objective quests, gameobject turn-ins, and
unusual custom rewards are not covered by the automatic path.

## Roll and redemption policy

* Evaluate every valid reward of the offered item, including competing slots,
  current usable gear and set bonuses. Follow up to four ascending exchanges
  using other already-owned costs. Do not reserve the same input twice.
* Need only when the award yields meaningful progression and mandatory
  non-farmable prerequisites are already owned. A delivery quest can still be
  planned when collectable materials are missing. Pending rolls are bounded.
* Protect potentially applicable award items, prerequisite armor and materials
  from routine sale, destruction, guild deposit and autonomous profession use.
  This is intentionally conservative; it may retain unused materials.
* Reconcile the actual inventory periodically, on award and at maintenance.
  No in-memory award event is needed after a login or restart. Reevaluate using
  current gear and spec rather than persisting stale target item IDs.
* Redeem only at a valid nearby NPC using ordinary purchase/quest completion
  APIs. Do not conjure rewards, bypass reputation or currency conditions, or
  manually destroy the input item. If requirements, space or NPC access are
  missing, retain the input.
* Solo bots may select the appropriate trade/quest destination through normal
  travel policy; grouped or controlled bots are not teleported away from their
  group. A group must visit the appropriate NPC before conversion. This is a
  deliberate change from remote inventory swaps.

The equipment evaluation estimates marginal set value using the existing stat
weights. It is not a full combat simulation and does not model every individual
set-bonus spell, enchant, stat cap or encounter.

## Pre-release/runtime checklist

Use disposable bots and the actual realm data at each enabled progression
bracket. Confirm the expected catalog routes and NPC interactions, including
faction and reputation. Award a token with/without its other costs, with
multiple eligible slots, with competing tokens, while in combat, with full bags,
and across logout/worldserver restart. Check inventory and equipment before and
after, including equipped prerequisite removal and exactly one reward per
exchange. Repeat for AQ delivery materials, class tier tokens, trophy plus
emblems, and the ICC base-to-normal-to-heroic chain. Test ordinary human
players and protected guild bots, and confirm no automatic remote purchases or
changes during combat. Validate direct armor drops independently.

The standalone tests exercise shared decision primitives and source integration
contracts; a full module build and actual realm execution remain required.
