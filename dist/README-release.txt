Hjalti + Canine Drives 0.26.41 - PRE-RELEASE
=============================================

An early public build: expect rough edges, and keep your saves backed up. Install it as one
mod with Mod Organizer 2 (Install a mod from archive) or Vortex.

What it is
----------
Hjalti is a husky companion (SN_Dog.esp). Canine Drives is the SKSE plugin and SkyrimNet
layer that gives him a dog's mind:

- Needs that rise and fall with time: hunger, affection, restlessness, tiredness, missing you.
- Things he does on his own when it's quiet: begs, naps (on his side, chin on his paws, or
  curled up tight in the cold), plays, play bows, wiggles with joy, rolls over, sniffs the
  ground, the air and the people he meets, sneezes, cocks his head at odd sounds, howls with
  bards, scavenges or steals food, hunts game he can take and eats what he catches.
- His senses: he smells threats and prey before you see them, and in a fight he knows
  who is doing what to whom.
- He learns from praise and scolding, dreams when he sleeps, greets you after you've
  been apart, and warms you when you're cold (with Frostfall).
- He grows with your level, and runes work into his coat as he witnesses dragon souls
  taken, each step bringing a gift: Frost Bite, Perseverance, Frost Step and Frost Howl.
- He has a will of his own: now and then he slips away for a few days, then comes looking
  for you and waits to be taken back.
- He gets wet and shakes it off, rolls in dead things, sings along with bards, and crouches
  low when you sneak.
- He fetches. See "The sphere" below.
- He's a dog: he barks and whines out loud. Speak to him over SkyrimNet's mind-link
  (telepathy) to hear his thoughts in words.

Where to find him
-----------------
Outside the Sleeping Giant Inn in Riverwood. He wanders around there until something
gives him a follow package; ask him to come along through SkyrimNet. Works on a new or
existing save; a new game is the cleanest start.

Talking to him
--------------
Activate him for plain dialogue lines: follow me, stay here, go home (these three use
SeverActions), feed him, pet him, and go find your ball (when it's lying somewhere).

The sphere
----------
His sphere isn't placed in the world yet, so for now get it from the console:
  help "Strange Sphere"
  player.additem <the MISC id it lists> 1
Having it teaches you the lesser power Throw the Sphere: equip it, hold the shout key to
wind up, release to throw. There is only ever one sphere; extra copies are removed.

Updating from 0.26.7
--------------------
Replace the old mod (don't merge): some prompt files were renamed, and leftovers would give
him the same instructions twice. Back up your save first. If he's away on a run-off and you
want him back at once, type runoff recover into Set Drives (Debug).

Requirements
------------
- Skyrim Special Edition / AE with Dawnguard
- SKSE64 and Address Library for SKSE Plugins
- SkyrimNet 1.1 or later
- SeverActions (his running about, sniffing and hunting use its travel package)
- PapyrusUtil SE
- Open Animation Replacer (his own animations: rollover, play bow, wiggle, sleep and
  lying poses, sniffs, sneeze, head tilt, barks)

Optional: Frostfall (he presses close and warms you when you're cold). Magelight UI 1.11 or
later (his in-game settings book and notification cards).

If you use BodyLanguage: it may describe Hjalti as naked or comment on his body. That's
a known gap; his own prompt tells him clothes mean nothing to a dog.

Settings
--------
SkyrimNet dashboard > Settings > Plugins > Canine Drives. Every number is adjustable and
changes apply within a few seconds, no restart needed. Worth knowing:

- Liveliness (General): Calm, Normal (the default) or Full Husky (as busy as 0.26.7 was).
- Run-off: switch his wanderings off, or change how often and how long he's gone.
- Carcass Meat (Feeding): 0 = he only eats animals (default), 1 = people too while you
  wear the Ring of Namira or are a werewolf, 2 = people too, always. Never children.
- Take Owned Food and Owners Charge You (Events), both on by default: when he's hungry he
  helps himself to food off people's tables or out of their packs, and the game counts it
  as YOUR theft, since a dog can't be fined. Expect bounties and angry innkeepers. Turn off
  Owners Charge You to keep the snacking without the crime, or Take Owned Food to stop it.
- Kill Bite Multiple (Events): prey whose health is within this many of his bites dies to
  his first bite; anything tougher is a real fight.
- Damage Taken / Bite / Armor / Health (Progression): tune how strong he gets.
- Set Drives (Debug): for testing, e.g. hunger=80 or souls=13 (souls=13 unlocks every
  gift at once; load a save from before to undo it), or rollover / playbow / wiggle /
  sneeze to see a move now.

Reporting problems
------------------
Open an issue at https://github.com/Nosimo-SN/Hjalti/issues with:
- What happened, and roughly when (game time or real time).
- Documents\My Games\Skyrim Special Edition\SKSE\CanineDrives.log
  (it's rewritten each launch, so copy it before restarting the game)
- Your SkyrimNet version and whether you use SeverActions' follow or another follower
  framework.

Credits and licence
-------------------
Canine Drives (CanineDrives.dll), its SkyrimNet layer and OAR configs are GPL-3.0-or-later;
see SKSE\Plugins\CanineDrives_LICENSE.txt. Source: https://github.com/Nosimo-SN/Hjalti

Hjalti's plugin, meshes, textures, animations and sounds are NOT under the GPL. They are
based on Bethesda's game assets or other modders' work (used with permission), or have
their own terms. Each group and its terms are listed under "Assets" in
SKSE\Plugins\CanineDrives_THIRD_PARTY_NOTICES.md.

- Sound effects (barks, whines, growls, sniffs, sneezes, eating, and the Frost Step, Frost
  Howl and Perseverance sounds, his songs and the rest) were generated with ElevenLabs (elevenlabs.io). They are
  shared for non-commercial use only.
- The sphere is reworked by script from vanilla Dwemer assets.
- Hjalti's meshes and textures are based on the vanilla Dawnguard husky. His animations
  were made by script from the vanilla dog skeleton and clips, using PyNifly
  (BadDogSkyrim) and serde-hkx.
- Built on CommonLibSSE-NG and SkyrimNet's plugin API.

Free and non-commercial. Requires, and does not include, Skyrim, SKSE and SkyrimNet.
