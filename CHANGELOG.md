# Changelog

## 0.26.36 (pre-release, 2026-12-14)

Updating from 0.26.7: replace the old mod folder, don't merge into it. Three prompt files were renamed, and leftovers
would give him the same instructions twice.

### New

- **Run-offs.** Now and then Hjalti slips away while you aren't looking, stays a few days at an inn or another spot,
  then comes looking for you and waits to be taken back. The first waits between trips are short and grow from there.
  Settings are under Run-off, including an off switch. To get him back at once, type `runoff recover` into Set Drives.
- **The sphere and fetch.** The lesser power Throw the Sphere (hold to wind up, release to throw) has its own player
  animation. He chases the sphere, carries it in his jaws and brings it back. There is one sphere, tracked wherever it
  goes, and he can be sent to find it. It isn't placed in the world yet: `help "Strange Sphere"` in the console, then
  `player.additem <id> 1`.
- **Dialogue lines:** follow me, stay here, go home, feed him, pet him, and go find your ball.
- **Wet coat** in four stages from rain and swimming; he shakes it off, or walks over and shakes on someone.
- **Stink roll:** he rolls in something dead and smells of it until it fades or he swims.
- **Singing:** two songs with their own animations; he walks over to a bard to join in.
- **Sneaking:** he crouches and stalks when you sneak, and when he's stealing food.
- **Downed:** he collapses when beaten, and gets up once his health recovers.
- **Sniffing** at a named person or thing.
- **Sleep:** breathing sounds, and people notice when he falls asleep and wakes.
- **Settings book:** an in-game settings page, and notification cards, with Magelight UI 1.11 or later (optional).
- **Liveliness** setting: Calm, Normal or Full Husky. Normal is the new default and is quieter than 0.26.7 was.
- More settings: Shake Splash Narration, Scent Narration, Food Request Popup.
- **C API versions 2 and 3** for other mods: his travels, errands (lead the player, fetch the sphere) and mod events.

### Changed

- His bio is now a wary stray who belongs to no one; trust is earned.
- Animations reworked: play bow, wiggle, rollover, sniffs, head tilt, sneeze, barks, shakes, lying and sleeping poses.
- The 0.26.7 barks, whines, growls, sniffs, sneezes, eating and gift sounds were remade, and new sounds added.
- Prompts and action descriptions reworded; hungry, he hunts or fishes before he begs, and orders to hunt are followed
  more reliably.
- He walks up to you before begging, can steal from your own pack, and can open doors.
- Scent alerts tell threats from animals.

### Fixed

- He stays out of brawls and duels unless he's attacked.
- He no longer freezes upright at the start of a nap, and naps don't cut a meal short.
- Head tracking no longer cancels his sneeze and sniffs.
- He gives up on fish he can't reach.
- Thunderchild's Spirit Animal effect no longer lands on him.

### Known issues

- Following a sneaking player, he falls behind and alternates between sneaking and running to catch up.
- When downed, he may not stay down.
- Not yet confirmed in game: fetching the sphere from far away (it works through several doors, from inside a castle to
  outside), and C API versions 2 and 3.

## 0.26.7 (pre-release, 2026-11-16)

First public build.
