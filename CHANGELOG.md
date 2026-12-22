# Changelog

## 0.26.46 (pre-release, 2026-12-20)

Covers 0.26.43 to 0.26.46, which were built and played but not released separately. Updating from 0.26.42: replace the
old mod folder. The DLL and SN_Dog.esp changed.

### New

- **Run-offs inside inns.** On a run-off to an inn he now goes in through its door and wanders the common room, instead
  of standing with his nose against the outside door. If the door is locked and nobody is watching, he goes in anyway.
- **"Go find your ball" survives a load.** A fetch you asked for is kept in the save and carries on after loading.
  An errand another mod started through the C API still ends with result "load".

### Fixed

- His dialogue lines could show but not be picked. Talking to him now wakes him from a nap and turns his AI back on, and
  the dialogue menu is told it may take a pick when the game's own "voice ready" notice never arrives.
- A run-off to an inn carried over from an older save, with him unloaded, no longer stalls.

### Changed

- Extra logging around his dialogue menu (topics, open menus, input) to track down any remaining unpickable lines.

### Known issues

- Confirmed in game: the ball fetch through load doors, carrying on after a save and reload, and him being a
  SeverActions companion again afterwards. Not yet confirmed: picking his dialogue lines after the fix, and run-offs
  inside inns.
- On a long fetch out of your sight he can be back sooner than the distance suggests.
- The known issues under 0.26.42 and earlier still apply.

## 0.26.42 (pre-release, 2026-12-15)

Updating from 0.26.41: replace the old mod folder. Only the DLL and version numbers changed.

### Fixed

- "Follow me, boy." makes him a SeverActions companion again when he still carries an old wait mark. He followed, but
  SeverActions didn't list him.

### Known issues

- The known issues under 0.26.41 and 0.26.36 still apply.

## 0.26.41 (pre-release, 2026-12-14)

Updating from 0.26.36: replace the old mod folder. Only the DLL and version numbers changed.

### Fixed

- He hunts when told to. Hunt was only offered while he was hungry or restless enough, no hunt had happened in the last
  10 minutes, and the game was much closer than his nose reaches, so at any other time he acted the part and went
  nowhere. An order now goes after anything he can smell, and if there is nothing he casts about and gives up.
- Name an animal and he goes for that kind, even when something else is nearer. Elk and deer count as the same.
- He eats what he catches. An attack order on the same kind of animal no longer pulls him off his kill, and he goes back
  to it if a fight interrupts him.
- He fishes and eats from a carcass when told to, hungry or not. The short wait between fishing tries stays.
- "Eat the rabbit" with a dead rabbit beside him sends him to it, instead of handing him food from your pack.

### Known issues

- Orders to hunt, fish or eat are recognised by English words only. In other languages he still does these when he's
  hungry or restless enough.
- He may take a salmon hanging on a rack when told to fish.
- Not yet confirmed in game: "eat the rabbit" sending him to the carcass.
- The known issues under 0.26.36 still apply.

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
