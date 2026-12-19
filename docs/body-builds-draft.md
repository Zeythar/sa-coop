# Body builds and the non-CJ skin buff (draft, decided 19.12.2026)

Played to San Fierro, the players found two gaps: a skin other than CJ's sprints slower (since upstream's 11.11 each
skin moves with its own model's animation set, and the game's speed comes from the animations), and fat has nothing
going for it. Decisions:

- **Skins keep their own animations** (upstream's choice, the players' wish). The gap is paid for, not closed.
- **Non-CJ skin buff:** a player in any skin but CJ's never tires sprinting (as CJ with full stamina) and takes 15%
  less damage (10% until the speeds were measured, 19.12.2026).
- **Two competing body builds.** In the game, the gym burns fat and builds muscle, eating builds fat and burns
  muscle; high muscle and high stamina go together, high fat goes with neither (the players' account, to confirm in
  the measuring session).
  - **Heavy (fat):** up to 20% less damage taken, knocked down less by blasts and blows. Pays for the slower sprint
    and climbing the game gives fat.
  - **Athlete, muscle half:** revives up to 25% faster, blows a little harder (on top of the game's own muscle bonus).
  - **Athlete, stamina half:** bleeds out up to 50% slower while downed, swims and climbs faster.
  - **Fat slows skins too** (decided 19.12.2026): a skin moves with its own animations, which fat does not change, so
    a non-CJ skin played as Heavy would keep its speed and stack 10% + 20% for nothing. Fat slows a skin's own
    animations by as much as it slows CJ (measured in the test session), so the build costs everyone the same.
  - Heavy wins the straight fight, the athlete wins the team's mobility and survival. Each half of the athlete counts
    on its own.
- **Scaling:** a buff starts at 50% of its stat and grows to full at 100%, so each gym or diner visit counts and one
  burger does not flip a build.
- **Cap:** all damage reductions together (class, build, skin, reviving) stop at 40% less.
- **Host switch:** "Body builds" on the F9 Game rules page, with the classes. The F2 window shows each player's build
  and its strength.
- Each game applies its own player's buffs from its own stats (the copies of the others carry their stats already).

Before the numbers are final: measure each skin's top speeds and CJ's at several fat, muscle and stamina levels
(a logged test session), so Heavy's 20% is set against what fat really costs.

## Built (19.12.2026, untested in play)

- The host's "Body builds" box on the F9 Game rules page (coop.ini and server.ini `body_builds`, Welcome::bodyBuilds).
- Heavy's damage reduction, the skin's 15% (first 10%) and never tiring, muscle's faster revives and harder blows, stamina's slower
  bleed-out, the 40% cap (features/body, Damage.cpp, Missions.cpp). The F2 window lists each player's build.
- The speed log used for the measurements below ("Body: sprint ..." in coop.log) was taken out again after them.
- Fat slowing a skin's own run and sprint (tested: a fat gfam1 lost 11% and 15%).
- Heavy stands up to half of the knockdowns at fat 1000 (a blow's or a blast's fall becomes a hit; "Body: Heavy stood
  a knockdown" in coop.log). The stamina half swims up to 20% and climbs up to 25% faster (the strokes' and the
  climb's animations). Both untested in play.

## Measured (19.12.2026, fat 0, stamina 250, muscle 860, 30 fps)

| Skin | Run (forward only) | Sprint |
|---|---|---|
| CJ (0) | 5.4 m/s | 12.6 m/s |
| SWAT (285) | 5.3 m/s (98%) | 8.2 m/s (65%) |
| male01 (7) | 4.8 m/s (88%) | 8.1 m/s (65%) |
| WMOICE (264) | 4.8 m/s (88%) | 6.8 m/s (54%) |
| gfam1, female (19999) | - | 6.1 m/s (48%) |

A skin runs nearly as fast as CJ and sprints at half to two thirds of his speed: the skin buff went from 10% to 15%.
Fat's cost to CJ is still to measure (a fat CJ save in slot 3).

## Measured again (19.12.2026, sprint taps counted, a flat street, 30 fps)

| Skin | Jog lean / fat | Held sprint lean / fat | Tapped sprint lean / fat |
|---|---|---|---|
| CJ (0) | 5.4 / 4.2 (-22%) | 11.0 / 7.8 (-29%) | 14.3 / 10.1 (-29%) |
| SWAT (285) | 5.3 / 5.3 | 6.3 / 6.3 | 7.6 / out of breath |
| WMOICE (264) | 4.8 / 4.8 | 6.3 / 6.3 | 8.0 / 8.2 |
| gfam1, female (19996) | 4.8 / 4.8 | 5.0 / 5.0 | 6.5 / 6.5 |

Lean is fat 0, muscle 860; fat is fat 1000, muscle 0; stamina 250 in both. The earlier 11.4 m/s skin sprints were downhill.
Tapping helps everyone by 20-30%, so skins sprint at about half of CJ's speed either way. Only CJ has fat animations:
fat cost a skin nothing. **Built:** a fat skin's run and sprint animations go slower by half of CJ's cost, 11% and 15%
at fat 1000, scaled like the buffs (nothing under fat 500), for our own ped and the teammates' copies.

