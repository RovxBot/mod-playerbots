# Raid reward progression

The optional AutoConvertTierTokens setting enables one shared catalogue, not a
per-raid list. It is built on demand from creature vendor inventories, extended
cost records, item templates and item-delivery quests. It indexes the inputs
to eligible equipment rewards and evaluates the actual class/spec, slot, owned
equipment and costs. The original vendor and quest data remain the authority for the costs and
eligibility of remote exchanges.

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
redeemed by this adapter; mixed-objective quests, gameobject turn-ins, limited
stock, and unusual scripted or NPC-dependent rewards are not covered.

## Roll and redemption policy

The same reconciliation runs for every active headless AI character: random,
autonomous, guildless, bot-owned guild, player-managed guild, and player-led
altbot. No guild, group, master, or autonomy permission is involved. A
client-controlled session is never eligible, even with optional AI attached.
The existing feature setting remains enabled by default.

* Evaluate every valid reward of the offered item, including competing slots,
  current usable gear and set bonuses. Follow up to four ascending exchanges
  to evaluate future gear, and require actual costs for redemption. Do not
  reserve the same input twice.
* Separate compatibility and reward planning from payment eligibility.
  Need useful missing components in any order, even before reputation,
  prerequisite quests, currencies, other tokens or predecessor armor are
  obtained. An already held award can justify missing components even when
  the final item is no longer an upgrade. Deduplicate pending rolls per
  item, not across unrelated components. Preserve normal loot permissions.
* Reserve the available portion of each held award plan and track its full
  demand separately; do not reserve one owned token for multiple outputs.
  Shared materials can be collected for multiple held awards. Allow a
  prerequisite or next-stage mark to share a planned slot.
* For an already awarded token, select the best eligible reward even when it
  is not an immediate equipment upgrade. Do not spend ordinary currency on a
  downgrade. Keep equipment selection separate from redemption. If one award
  is blocked, try the other eligible owned awards before ordinary purchases.
* Protect potentially applicable award items, prerequisite armor and materials
  from routine sale, destruction, guild deposit and autonomous profession use.
  Factory resets preserve outstanding award inputs and catalogue output gear,
  including protected bag contents, regardless of guild ownership. This is
  intentionally conservative; compatible materials are protected even if
  the main token or reputation is still missing. It may retain excess materials
  and gear until relevant outputs are obtained.
* Reconcile the actual inventory periodically, on award and at maintenance.
  No in-memory award event is needed after a login or restart. Reevaluate using
  current gear and spec rather than persisting stale target item IDs.
* Redeem remotely from the validated vendor or quest catalogue, regardless of
  group membership or whether the relevant raid instance is loaded. No special
  travel target, teleport or spawned vendor is needed.
* Validate class/race, level, reputation, vendor conditions, exact extended
  costs and discounted gold price before purchase. Limited stock is not
  eligible. Source-dependent conditions that cannot be evaluated without a
  creature fail closed. Keep the original token if requirements are not met.
* Preflight each exact carried or equipped input stack and an empty reward
  position before committing a vendor exchange. Place the reward first and
  then consume the validated payment synchronously on the map thread. Full
  bags defer even when payment would free a slot. Normal character persistence
  applies; crash/restart durability still needs live validation.
* Use actual quest start/end relations, eligibility, completion and reward
  methods for delivery quests, with the bot as the local quest context.
  Source-spell quests are not accepted remotely. NPC-specific quest scripts
  are not invoked by the remote adapter; validate the supported realm quests
  before rollout.

The equipment evaluation estimates marginal set value using the existing stat
weights. It is not a full combat simulation and does not model every individual
set-bonus spell, enchant, stat cap or encounter.

## Pre-release/runtime checklist

Use disposable bots and the actual realm data at each enabled progression
bracket. Confirm the expected catalogue routes, faction and reputation, including
Hyjal and AQ40 while the instances are unloaded. Repeat while in a player guild
and grouped far from the reward NPC. Repeat with random, autonomous, guildless,
bot-owned guild and player-led altbot characters. Award a token whose best output
is a sidegrade, verify redemption without forced equipping, and verify a failed
exchange does not block another eligible token. Force a routine inventory reset
while a token or prerequisite is held. Award a token with/without its other costs, with
multiple eligible slots, with competing tokens, while in combat, with full bags,
and across logout/worldserver restart. Check inventory and equipment before and
after, including equipped prerequisite removal and exactly one reward per
exchange. Repeat for AQ delivery materials in both orders (scarabs/idols before
token, token before materials), below and at required reputation. Test two
held awards sharing materials, distinct simultaneous loot rolls, trophy before
emblems, and heroic mark before normal mark and armor. Test ordinary human
players and protected guild bots, and confirm no purchases or gear changes
during combat, travel away from a group, or bypass of restricted conditions. Validate direct armor drops independently.

The standalone tests exercise shared decision primitives and source integration
contracts; a full module build and actual realm execution remain required.
