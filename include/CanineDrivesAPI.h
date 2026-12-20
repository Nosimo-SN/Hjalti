/*
 * CanineDrivesAPI.h - C API exported by CanineDrives.dll (Canine Drives 0.26.6 and later; API version 2 adds the
 * travel functions, version 3 the errands and the sphere, at the end of this file).
 * SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 Nosimo-SN.
 *
 * Resolve the exports with GetProcAddress on GetModuleHandleW(L"CanineDrives.dll"). No Papyrus or ESP dependency.
 *
 *   typedef uint32_t (*CDAPI_GetVersion_t)(void);
 *   typedef uint32_t (*CDAPI_GetSnapshot_t)(uint32_t actorRefID, void* output, uint32_t outputSize);
 *
 * CDAPI_GetVersion returns the API version (CDAPI_VERSION for this header). A later version only appends fields to
 * the snapshot, so code written for version 1 keeps working: pass sizeof(CDAPI_SnapshotV1) and read what you know.
 *
 * CDAPI_GetSnapshot copies the latest published snapshot into output and returns 1, or returns 0 (output untouched)
 * when output is NULL, outputSize < sizeof(CDAPI_SnapshotV1), actorRefID is not the tracked dog's reference, or no
 * snapshot has been published since the game started or since the last save load / new game reset.
 * Safe from any thread: it takes one lock and copies plain data. It touches no game objects and changes nothing.
 * Canine Drives publishes a fresh snapshot about once a second while a game is running.
 */
#ifndef CANINE_DRIVES_API_H
#define CANINE_DRIVES_API_H

#include <stdint.h>

#define CDAPI_VERSION 3u

/* Activity: what the dog is doing. Values are frozen; new ones are only ever added. Treat any value you don't
 * recognize as a generic activity. */
#define CDAPI_ACTIVITY_UNKNOWN    0u  /* not loaded, not found, or none of the below */
#define CDAPI_ACTIVITY_AWAKE      1u  /* awake, following or idle */
#define CDAPI_ACTIVITY_EATING     2u  /* eating: food handed over or found, his catch, or a carcass */
#define CDAPI_ACTIVITY_NAPPING    3u  /* napping (asleep, lying down) */
#define CDAPI_ACTIVITY_HUNTING    4u  /* stalking or chasing prey */
#define CDAPI_ACTIVITY_SNIFFING   5u  /* following a scent */
#define CDAPI_ACTIVITY_PLAYING    6u  /* restless play: running about, zoomies */
#define CDAPI_ACTIVITY_FISHING    7u  /* going after fish in the water */
#define CDAPI_ACTIVITY_SCAVENGING 8u  /* going for food lying about, snatching food, or heading to a carcass */
#define CDAPI_ACTIVITY_GREETING   9u  /* going to greet someone */
#define CDAPI_ACTIVITY_WARMING    10u /* keeping the player warm against the cold */
#define CDAPI_ACTIVITY_FIGHTING   11u /* in combat */

/* Need tier: Canine Drives' own tiers, the same ones that put a need into his prompt. A tier rises as soon as the
 * value reaches its threshold and falls only once the value is hysteresis below it. */
#define CDAPI_TIER_CONTENT    0u
#define CDAPI_TIER_NOTICEABLE 1u
#define CDAPI_TIER_STRONG     2u
#define CDAPI_TIER_URGENT     3u

/* Flags. A warning flag is set while that need's tier is noticeable or higher (the point at which the need reaches
 * his prompt), with the hysteresis above, so it doesn't flicker at the threshold. */
#define CDAPI_FLAG_HUNGER_WARNING 0x00000001u
#define CDAPI_FLAG_TIRED_WARNING  0x00000002u

/* Every field is 4 bytes: no padding, the same layout for any compiler. Booleans are uint32_t 0 or 1. */
typedef struct CDAPI_SnapshotV1
{
	uint32_t structSize;           /* sizeof(CDAPI_SnapshotV1) as built into the DLL: 56 for version 1 */
	uint32_t apiVersion;           /* CDAPI_VERSION of the DLL */
	uint32_t dogRefID;             /* the tracked dog's reference FormID (runtime, load-order resolved) */
	uint32_t enabled;              /* 1 while Canine Drives is enabled in its settings (drives move), else 0 */
	float    hunger;               /* 0-100, unrounded; higher = hungrier */
	float    tiredness;            /* 0-100, unrounded; higher = more tired */
	float    thresholdNoticeable;  /* tier thresholds (0-100), shared by every drive */
	float    thresholdStrong;
	float    thresholdUrgent;
	float    hysteresis;           /* how far below a threshold a value must fall before its tier drops */
	uint32_t hungerTier;           /* CDAPI_TIER_* */
	uint32_t tiredTier;            /* CDAPI_TIER_* */
	uint32_t flags;                /* CDAPI_FLAG_* */
	uint32_t activity;             /* CDAPI_ACTIVITY_* */
} CDAPI_SnapshotV1;

#ifdef __cplusplus
static_assert(sizeof(CDAPI_SnapshotV1) == 56, "CDAPI_SnapshotV1 layout changed");
extern "C" {
#endif

#ifdef CANINE_DRIVES_EXPORTS
#	define CDAPI_EXPORT __declspec(dllexport)
#else
#	define CDAPI_EXPORT __declspec(dllimport)
#endif

CDAPI_EXPORT uint32_t CDAPI_GetVersion(void);
CDAPI_EXPORT uint32_t CDAPI_GetSnapshot(uint32_t actorRefID, void* output, uint32_t outputSize);

/* ---- Travel (API version 2) -------------------------------------------------------------------------------------
 * Where the dog is in his wandering ("run-off"), for mods that leave clues about him or steer him. Check
 * CDAPI_GetVersion() >= 2, or simply that GetProcAddress finds the functions.
 *
 *   typedef uint32_t (*CDAPI_GetTravel_t)(uint32_t actorRefID, void* output, uint32_t outputSize);
 *   typedef uint32_t (*CDAPI_RequestReturn_t)(uint32_t actorRefID);
 *   typedef uint32_t (*CDAPI_RequestTravel_t)(uint32_t actorRefID, uint32_t targetRefID, const char* placeName);
 *
 * Game times are in game days, the same clock as Papyrus Utility.GetCurrentGameTime() (GameDaysPassed).
 * Names are UTF-8, NUL-terminated, cut short if too long, and empty when unknown.
 */

/* Travel state. Values are frozen; new ones are only ever added. */
#define CDAPI_TRAVEL_UNKNOWN     0u  /* dead, or nothing known */
#define CDAPI_TRAVEL_WITH_PLAYER 1u  /* recruited: travelling with the player as a follower */
#define CDAPI_TRAVEL_UNRECRUITED 2u  /* not a follower and not on a trip: at home, or left somewhere by the player.
                                        CDAPI_TRAVEL_FLAG_EVER_RECRUITED tells a dog the player never took along
                                        from one they parted with */
#define CDAPI_TRAVEL_TRAVELLING  3u  /* on his way to the destination */
#define CDAPI_TRAVEL_STAYING     4u  /* arrived: hanging about at the destination */
#define CDAPI_TRAVEL_RETURNING   5u  /* on his way back to the player (destinationRefID is the player, 0x14) */
#define CDAPI_TRAVEL_WAITING     6u  /* found the player again and stays by where they met, not yet taken back; if the
                                        player leaves him there he gives up and sets off on a new trip */

#define CDAPI_TRAVEL_FLAG_EVER_RECRUITED 0x00000001u /* he has been the player's follower at some point in this save */
#define CDAPI_TRAVEL_FLAG_LOCATION_LIVE  0x00000002u /* currentLocation was read from the game for this snapshot; unset,
                                                        it is where he is taken to be (the town he stays in) or where
                                                        he was last known to be (travelling out of sight) */
#define CDAPI_TRAVEL_FLAG_LOADED         0x00000004u /* his 3D is loaded: he is in the player's part of the world */
#define CDAPI_TRAVEL_FLAG_HELD           0x00000008u /* a CDAPI_RequestTravel trip: he stays at the destination until
                                                        asked to move again (no return of his own accord) */

/* Every field is a multiple of 4 bytes: no padding, the same layout for any compiler. */
typedef struct CDAPI_TravelV1
{
	uint32_t structSize;             /* sizeof(CDAPI_TravelV1) as built into the DLL: 368 for version 2 */
	uint32_t apiVersion;             /* CDAPI_VERSION of the DLL */
	uint32_t dogRefID;               /* the tracked dog's reference FormID (runtime) */
	uint32_t state;                  /* CDAPI_TRAVEL_* */
	uint32_t flags;                  /* CDAPI_TRAVEL_FLAG_* */
	uint32_t tripID;                 /* counts his trips in this save, kept in the save: a new number each time he sets
	                                    off for a destination (also when he gives up waiting and wanders on, or sets
	                                    out to find the player from home). Between trips it keeps the last trip's
	                                    number; 0 = no trip yet. (tripID, state) names one leg of one trip. */
	float    leftGameTime;           /* when this trip began; 0 when not on a trip */
	float    arrivedGameTime;        /* when he reached the destination; 0 until he has, and when not on a trip */
	float    stateSinceGameTime;     /* when the current state began (with the player or unrecruited: when his last
	                                    trip ended); 0 if unknown */
	uint32_t currentLocationID;      /* the Location (LCTN) form he is in, 0 if unknown */
	uint32_t destinationLocationID;  /* the destination's Location form, 0 if none or unknown */
	uint32_t destinationRefID;       /* the reference he is heading for or staying by; 0 when not on a trip */
	char     currentLocation[128];   /* where he is now: the named location he stands in ("Riverwood", "The Bannered
	                                    Mare"). See CDAPI_TRAVEL_FLAG_LOCATION_LIVE. */
	char     destination[128];       /* where he means to go, or is staying: "the Bannered Mare"; empty when not on a
	                                    trip and while returning to the player */
	char     destinationWhere[64];   /* and where that is: "in Whiterun", "near Riverwood" */
} CDAPI_TravelV1;

#ifdef __cplusplus
static_assert(sizeof(CDAPI_TravelV1) == 368, "CDAPI_TravelV1 layout changed");
#endif

/* Copies the latest travel snapshot (published about once a second) into output and returns 1; returns 0 (output
 * untouched) on the same conditions as CDAPI_GetSnapshot, with sizeof(CDAPI_TravelV1). Safe from any thread; read-only. */
CDAPI_EXPORT uint32_t CDAPI_GetTravel(uint32_t actorRefID, void* output, uint32_t outputSize);

/* Asks him to come and find the player: he stops what his trip has him doing and makes his way to them, greets them
 * and waits to be taken back (states RETURNING, then WAITING). Works while he is on a trip, and while he is
 * unrecruited (he sets out from where he is; a new tripID). Returns 1 when the request was queued, 0 when actorRefID
 * is not the tracked dog or he is with the player already as far as the last snapshot knows. Safe from any thread:
 * the work runs on the game thread a moment later, so watch CDAPI_GetTravel for the outcome. */
CDAPI_EXPORT uint32_t CDAPI_RequestReturn(uint32_t actorRefID);

/* Asks him to travel to a reference (a marker, a door, anything placed) and stay there: a new trip (new tripID),
 * TRAVELLING then STAYING, with CDAPI_TRAVEL_FLAG_HELD. He stays until the next CDAPI_RequestTravel or
 * CDAPI_RequestReturn, or until the player recruits him. targetRefID must be a persistent reference (one the game can
 * find while its cell is unloaded); the player's reference (0x14) is the same as CDAPI_RequestReturn. placeName is
 * what he and the people around him call the place ("the old mill"), copied before the call returns; NULL or empty
 * uses the target's location name. If he is the player's follower at the time he leaves them, with the usual
 * notice to the player. Returns 1 when queued, 0 when actorRefID is not the tracked dog or targetRefID is 0. Safe
 * from any thread; a target that can't be found is logged in CanineDrives.log and the request dropped. */
CDAPI_EXPORT uint32_t CDAPI_RequestTravel(uint32_t actorRefID, uint32_t targetRefID, const char* placeName);

/* ---- Errands and the sphere (API version 3) ---------------------------------------------------------------------
 * Send the dog to lead the player somewhere, or to fetch his sphere, from another mod (a quest, a rumor, a story
 * beat), and follow how it goes. Check CDAPI_GetVersion() >= 3, or that GetProcAddress finds the functions.
 *
 *   typedef uint32_t (*CDAPI_StartLead_t)(uint32_t actorRefID, uint32_t targetRefID, float radius,
 *                                         const char* description, uint32_t flags);
 *   typedef uint32_t (*CDAPI_StartFetchSphere_t)(uint32_t actorRefID, uint32_t flags);
 *   typedef uint32_t (*CDAPI_CancelErrand_t)(uint32_t actorRefID, uint32_t errandID);
 *   typedef uint32_t (*CDAPI_GetErrand_t)(uint32_t actorRefID, void* output, uint32_t outputSize);
 *   typedef uint32_t (*CDAPI_GetSphere_t)(void* output, uint32_t outputSize);
 *   typedef uint32_t (*CDAPI_PlaceSphere_t)(uint32_t holderRefID);
 *
 * One errand at a time. Starting one replaces the running one (which ends as CANCELLED). Errands started
 * through this API don't survive a save load: one under way when the game is loaded ends with result "load". A sphere
 * fetch the player asked for directly is kept in the save and carries on.
 *
 * Mod events (SKSE ModEvents, for Papyrus: RegisterForModEvent(name, "Callback") with
 * Event Callback(String eventName, String strArg, Float numArg, Form sender)):
 *   CanineDrives_ErrandArrived  numArg = errandID, sender = the target   - a lead reached its target (he waits there)
 *   CanineDrives_ErrandEnded    numArg = errandID, strArg = the result, sender = the target (may be None)
 *   CanineDrives_SphereMoved    numArg = the CDAPI_SPHERE_* value, sender = the holder or the sphere in the world
 *
 * Results (strArg of ErrandEnded, and CDAPI_ErrandV1.result): "reached" (the player came to the lead's target),
 * "fetched" (he brought the sphere back), "cancelled", "replaced", "failed: <why>", "load".
 */

/* Errand mode */
#define CDAPI_ERRAND_MODE_NONE  0u
#define CDAPI_ERRAND_MODE_LEAD  1u  /* he goes ahead of the player at their pace, waits if they fall behind, and stays at
                                       the target barking until they come */
#define CDAPI_ERRAND_MODE_FETCH 2u  /* he goes for his sphere alone, takes it (off the ground or out of a container, even
                                       out of sight), and brings it back to the player wherever they are */

/* Errand state. Values are frozen; new ones are only ever added. */
#define CDAPI_ERRAND_IDLE        0u  /* no errand yet in this session */
#define CDAPI_ERRAND_GOING       1u  /* on his way to the target */
#define CDAPI_ERRAND_WAITING     2u  /* lead: stopped to let the player catch up */
#define CDAPI_ERRAND_AT_TARGET   3u  /* lead: at the target, waiting for the player (CDAPI_ERRAND_FLAG_STAY: until
                                        cancelled) */
#define CDAPI_ERRAND_RETURNING   5u  /* fetch: has the sphere and is on his way back to the player */
#define CDAPI_ERRAND_DONE        6u  /* ended well: see result */
#define CDAPI_ERRAND_FAILED      7u  /* ended badly: see result */
#define CDAPI_ERRAND_CANCELLED   8u  /* cancelled, replaced, or lost to a load */

/* Errand flags (CDAPI_StartLead / CDAPI_StartFetchSphere) */
#define CDAPI_ERRAND_FLAG_SILENT  0x00000001u /* no narration or barks about it for SkyrimNet (the mod tells the story) */
#define CDAPI_ERRAND_FLAG_RUN     0x00000002u /* lead: always at a run, not at the player's pace */
#define CDAPI_ERRAND_FLAG_NO_WAIT 0x00000004u /* lead: don't stop for the player on the way */
#define CDAPI_ERRAND_FLAG_STAY    0x00000008u /* lead: when the player arrives, ErrandArrived/"reached" is sent but he stays
                                                 at the target until CDAPI_CancelErrand */
#define CDAPI_ERRAND_FLAG_LOADED  0x00010000u /* (state only) his 3D is loaded right now */

typedef struct CDAPI_ErrandV1
{
	uint32_t structSize;          /* sizeof(CDAPI_ErrandV1) as built into the DLL: 232 for version 3 */
	uint32_t apiVersion;
	uint32_t dogRefID;
	uint32_t errandID;            /* the latest errand of this session (0 = none yet) */
	uint32_t mode;                /* CDAPI_ERRAND_MODE_* */
	uint32_t state;               /* CDAPI_ERRAND_* */
	uint32_t flags;               /* the start flags, plus CDAPI_ERRAND_FLAG_LOADED */
	uint32_t targetRefID;         /* what he's heading for (for a fetch, the sphere or its holder; 0x14 while
	                                 returning) */
	float    startedGameTime;     /* game days */
	float    stateSinceGameTime;
	float    targetDistance;      /* game units, or -1 when not in the same cell/worldspace */
	float    playerDistance;      /* game units, or -1 when not in the same cell/worldspace */
	char     description[128];    /* what he's leading to, as given ("the old mill"), or what he's fetching */
	char     result[56];          /* see Results above; empty while under way */
} CDAPI_ErrandV1;

/* Where the sphere is. */
#define CDAPI_SPHERE_UNKNOWN   0u  /* not seen yet in this save */
#define CDAPI_SPHERE_PLAYER    1u  /* in the player's inventory */
#define CDAPI_SPHERE_DOG       2u  /* in the dog's jaws */
#define CDAPI_SPHERE_WORLD     3u  /* lying in the world (sphereRefID) */
#define CDAPI_SPHERE_CONTAINER 4u  /* in a container (holderRefID) */
#define CDAPI_SPHERE_ACTOR     5u  /* carried by someone other than the player or the dog (holderRefID) */

typedef struct CDAPI_SphereV1
{
	uint32_t structSize;          /* sizeof(CDAPI_SphereV1) as built into the DLL: 240 for version 3 */
	uint32_t apiVersion;
	uint32_t where;               /* CDAPI_SPHERE_* */
	uint32_t sphereRefID;         /* the sphere in the world, while WORLD; else 0 */
	uint32_t holderRefID;         /* the container or actor, while CONTAINER or ACTOR; else 0 (player/dog: their ref) */
	uint32_t cellID;              /* where it is (the sphere or its holder), when known */
	uint32_t worldspaceID;
	uint32_t locationID;
	float    x, y, z;
	uint32_t loaded;              /* 1 while that cell is loaded */
	char     place[128];          /* "Riverwood", "Bleak Falls Barrow", empty if unknown */
	char     holderName[64];
} CDAPI_SphereV1;

#ifdef __cplusplus
static_assert(sizeof(CDAPI_ErrandV1) == 232, "CDAPI_ErrandV1 layout changed");
static_assert(sizeof(CDAPI_SphereV1) == 240, "CDAPI_SphereV1 layout changed");
#endif

/* Leads the player to targetRefID (any reference: a marker, a door, a person, a container), in any cell or
 * worldspace; the target is made persistent for the errand, so it can be found while its cell is unloaded. radius:
 * how close he goes (<= 0: 250 units). description: what the place is, for him and the people around ("the bandit
 * camp"), copied before the call returns; NULL or empty uses the target's name. Returns the new errandID, or 0 when
 * actorRefID isn't the tracked dog or targetRefID is 0. Safe from any thread; the errand starts on the game thread a
 * moment later (a target that can't be found ends it at once: FAILED, "failed: no target"). */
CDAPI_EXPORT uint32_t CDAPI_StartLead(uint32_t actorRefID, uint32_t targetRefID, float radius, const char* description, uint32_t flags);

/* Sends him for his sphere wherever it is (see CDAPI_GetSphere): lying in the world or in a container he takes it
 * and brings it back. If someone is carrying it (CDAPI_SPHERE_ACTOR) he never takes it from them: the errand becomes
 * a lead to that person, who the player has to deal with (fight, persuade, trade). Returns the errandID, or 0 as
 * above; ends at once with "failed: ..." when the sphere is with the player, the dog, or nowhere known. */
CDAPI_EXPORT uint32_t CDAPI_StartFetchSphere(uint32_t actorRefID, uint32_t flags);

/* Cancels the running errand (errandID 0 = whatever is running). He goes back to following the player. Returns 1
 * when queued. */
CDAPI_EXPORT uint32_t CDAPI_CancelErrand(uint32_t actorRefID, uint32_t errandID);

/* Copies the errand snapshot (published about once a second) into output. Returns 1, or 0 on the usual conditions
 * with sizeof(CDAPI_ErrandV1). Safe from any thread; read-only. */
CDAPI_EXPORT uint32_t CDAPI_GetErrand(uint32_t actorRefID, void* output, uint32_t outputSize);

/* Copies where the sphere is into output (sizeof(CDAPI_SphereV1)). Returns 1, or 0 when output is too small or
 * Canine Drives isn't in a game. Safe from any thread; read-only. */
CDAPI_EXPORT uint32_t CDAPI_GetSphere(void* output, uint32_t outputSize);

/* Moves the one sphere into holderRefID's inventory (a container, or an NPC such as a quest's boss) from wherever it
 * is: the player's pack, the dog's jaws, the ground, another holder. There is only ever one sphere: Canine Drives
 * removes any copy that appears elsewhere. The holder is kept persistent while it holds the sphere, so the dog can
 * find it in an unloaded cell. If the player has never had the sphere, one is created in the holder. Returns 1 when
 * queued, 0 when holderRefID is 0. Safe from any thread. */
CDAPI_EXPORT uint32_t CDAPI_PlaceSphere(uint32_t holderRefID);

#ifdef __cplusplus
}
#endif

#endif /* CANINE_DRIVES_API_H */
