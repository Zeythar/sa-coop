# Co-op weapon balance: draft

A host setting (`coop.ini`: vanilla or co-op balance) that every game applies in memory when it joins. `weapon.dat` is
not edited, and single-player is untouched. Every value below is a field of `data\weapon.dat`'s gun lines
(CWeaponInfo), one per skill level.

Values are written **poor / gangster / hitman**. **Bold** = changed, (was …) = the vanilla value.
Fire rate is the firing animation's loop (frames, 30 per second): a shorter loop fires faster.

Unchanged: minigun, flamethrower, rocket launchers, grenades and thrown weapons, sniper rifle, gadgets.

## Pistols

| | Pistol | Silenced pistol | Desert Eagle |
|---|---|---|---|
| **Role** | dual-wield fighter, mobile | precision, quiet | hand cannon, slow and shaky |
| Damage | **30 / 30 / 30** (was 25) | 40 / 40 / 40 | 70 / **120** / 140 (was 70 / 140 / 140) |
| Magazine | 17 / 17 / 34 (dual) | **12 / 12 / 12** (was 17) | 7 / 7 / 7 |
| Accuracy | **0.80** / 1.0 / 1.25 (was 0.75) | **1.1 / 1.4 / 1.7** (was 1.0 / 1.25 / 1.5) | 0.75 / **0.9 / 1.0** (was 1.0 / 1.25) |
| Move speed aiming | 1.0 / **1.1 / 1.2** (was 1.0) | 1.0 / **1.1 / 1.2** (was 1.2 / 1.5) | 1.0 / **1.0 / 1.1** (was 1.2 / 1.5) |
| Range | 30 / 35 / 35 | 30 / **38 / 40** (was 35) | 30 / 35 / **40** (was 35) |
| Fire loop | 6-17 / 6-15 / 6-18 | 6-20 / 6-18 / 6-17 | 6-36 / **6-32 / 6-30** (was 6-30 / 6-28) |

## Shotguns (damage is per pellet; the pellet count is fixed in the game code)

| | Shotgun | Sawn-off | Combat shotgun (SPAS-12) |
|---|---|---|---|
| **Role** | hardest single hit, longest reach | devastating up close, dual, useless past ~15 m | all-rounder, best nowhere |
| Damage | **14** (was 10) | **14** (was 10) | **11** (was 15) |
| Magazine | 1 / 1 / 1 | 2 / 2 / 4 (dual) | 7 / 7 / 7 |
| Accuracy | **1.1 / 1.3 / 1.5** (was 1.0 / 1.2 / 1.4) | **0.6 / 0.7 / 0.8** (was 0.7 / 0.8 / 0.9) | **1.2 / 1.4 / 1.6** (was 1.4 / 1.8 / 2.0) |
| Move speed aiming | 1.0 / 1.1 / 1.3 | 1.0 / **1.2 / 1.4** (was 1.1 / 1.3) | 1.0 / 1.0 / 1.2 |
| Range | **45 / 50 / 55** (was 40) | **15 / 18 / 20** (was 30 / 35 / 35) | **35 / 38** / 40 (was 40 / 40) |
| Fire loop | 6-40 / 6-38 / 6-38 | 6-15 / 6-15 / 6-15 | **6-20 / 6-18 / 6-18** (was 6-18 / 6-16 / 6-16) |

## SMGs

| | Micro Uzi | Tec-9 | MP5 |
|---|---|---|---|
| **Role** | fastest fire, short range: drive-bys | slower, harder-hitting twin | accurate at medium range, on the move |
| Damage | **18** (was 20) | **24** (was 20) | 25 |
| Magazine | 50 / 50 / 100 (dual) | 50 / 50 / 100 (dual) | 30 / 30 / 30 |
| Accuracy | **0.7 / 1.0 / 1.05** (was 0.75 / 1.05 / 1.1; 0.6 / 0.8 / 0.9 until 19.12.2026, too inaccurate in play) | **0.7 / 0.95 / 1.05** (was 0.75 / 1.05 / 1.1) | **0.85 / 1.1 / 1.35** (was 0.75 / 1.0 / 1.2) |
| Move speed aiming | **1.1 / 1.2 / 1.3** (was 1.0) | 1.0 / 1.0 / 1.0 | 1.1 / 1.3 / 1.5 |
| Range | **25 / 28 / 30** (was 30 / 35 / 35) | 30 / **32** / 35 (was 35) | **45 / 50 / 55** (was 40 / 45 / 45) |
| Fire loop | **6-9** (was 6-10): ~10 shots/s | 11-15: ~7.5 shots/s | 6-9: ~10 shots/s |

## Rifles

| | AK-47 | M4 | Country rifle |
|---|---|---|---|
| **Role** | hard-hitter, wins close and medium fights | precise, wins at range | fast follow-up shots, no scope |
| Damage | **40** (was 30) | **27** (was 30) | **100** (was 75) |
| Magazine | 30 / 30 / 30 | **40 / 40 / 40** (was 50) | 1 |
| Accuracy | 0.40 / 0.50 / 0.60 | **0.50 / 0.70 / 0.90** (was 0.45 / 0.65 / 0.80) | 1.0 |
| Move speed aiming | 0.9 / 1.0 / 1.1 | 0.9 / 1.0 / 1.1 | 1.2 |
| Range | **60 / 60 / 65** (was 70) | 90 / **95 / 100** (was 90) | 100 |
| Lock-on range | 40 / 45 / 50 | **45 / 50 / 55** (was 40 / 45 / 50) | 55 |
| Fire loop | **6-11** (was 6-10): ~6 shots/s | 6-10: ~7.5 shots/s | **6-14** (was 6-17) |

## Hits to kill a 100-health enemy (no armour)

| | Vanilla | Draft |
|---|---|---|
| Pistol | 4 | 4 |
| Silenced pistol | 3 | 3 |
| Desert Eagle | 1 | 1 at hitman, 1 at gangster |
| Micro Uzi | 5 | 6 |
| Tec-9 | 5 | 5 |
| MP5 | 4 | 4 |
| AK-47 | 4 | **3** |
| M4 | 4 | 4 |
| Country rifle | 2 | **1** |

Damage per second at hitman, every shot landing: AK 240 (was 225), M4 200 (was 225), MP5 250, Uzi 180 (×2 dual),
Tec-9 180 (×2 dual). In practice the AK lands fewer shots at range and the M4 more.

## Decided (15.12.2026)

- **Enemies keep the vanilla values.** The game has one weapon table for everyone, so the mod applies the values above
  to the players' own shots only (damage between players is already decided by the shooter's game).
- Friendly fire uses the players' values: the AK does 40 to a teammate per stray hit (the stray-bullet rule still
  applies).
- Fire-loop changes still need testing in game: a loop that cuts the animation short can look odd.

# Classes

Each player picks a crew role: better with some weapons, and one way to help the others. No weapon is locked.

| Class | Weapons | Passive | Team role |
|---|---|---|---|
| Enforcer | shotguns, AK-47 | 25% less damage taken, harder melee | even less damage taken while reviving |
| Triggerman | M4, sniper rifle, country rifle, silenced pistol | 20% more accurate with them | an enemy he aims at shows on everyone's radar for 10 s |
| Wheelman | Micro Uzi, Tec-9, MP5 | dual SMGs: drive-bys | the car he drives takes 40% less damage |
| Street Doc | pistol, Desert Eagle | dual pistols | revives 2x faster, revived players get up at full health, heals a standing teammate +50 once a minute (the one exception to hard mode's no healing) |

## Decided (15.12.2026)

- **Class weapons always count as hitman** (dual-wield where the game has it), even at the start of a new game.
- **Other weapons are capped at gangster** while classes are on. The cap is only the skill level the game reads while
  playing: the real skill stats keep growing and are saved as normal, and turning classes off gives them back.
  Weapons with no skill levels (sniper rifle, country rifle, rocket launchers, minigun) are not affected.
- **Classes are not unique:** several players may run the same class. The specialties should make the team want each
  one.
- **A class is switched only outside missions.**
- **The host turns classes on or off**, like hard mode.
- **Headshots on hard mode's tough enemies** (decided 15.12.2026): a heavy gun (Desert Eagle, shotguns, AK-47, M4) does
  3× damage instead of the game's instant kill; light guns (pistols, SMGs) 2× as before; the sniper and country rifles
  still kill. Enemies who are not tough keep the game's headshots.
- **Triggerman's spotting** (decided 15.12.2026): while aiming, he presses the mark key (decided 16.12.2026: a deliberate
  call, not automatic on aim; changeable in the F9 window's keys, default middle mouse button, a free gamepad button to
  pick when building it), and the enemy under his crosshair or locked on gets a yellow radar blip and the marker over its
  head in every player's game for 10 s. One mark per Triggerman: a new one moves it. A mission's own blip on the same
  person stays. While marked, it takes **+25% damage from the other players** (not from the Triggerman himself). Never
  a player or a friend.

## Build order

1. Player-only weapon values (the weapon balance above): needed with or without classes. **Built.**
2. Class choice (F2 window, saved per player on the host, shown on name tags) and weapon specialisation (the skill
   levels). **Built.** A player with no class picked has every gun at gangster at most.
3. Enforcer damage reduction, Street Doc revive bonuses. **Built** (Enforcer: 25% less damage, 50% less while
   holding a revive, melee 50% harder; Street Doc: revives twice as fast, the revived get up at full health).
4. Wheelman's tougher car. **Built** (each frame, 40% of the health the car he drives lost is given back).
5. Street Doc's heal, Triggerman's radar spotting. **Built** (one class ability key: middle mouse button, right stick
   click on a gamepad; heal within 4 m; mark: blip and arrow for 10 s, +25% from the others).
