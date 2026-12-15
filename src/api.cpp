// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Nosimo-SN. Part of Canine Drives.
//
// The C API (include/CanineDrivesAPI.h): other DLLs resolve these with GetProcAddress. All are safe from any thread:
// the getters read the snapshots Drives::Publish and RunOff::Update leave behind their locks and touch nothing else;
// the two requests only queue work for the game thread.
#include "drives.h"
#include "errand.h"
#include "runoff.h"
#include "sphere.h"

extern "C" {

CDAPI_EXPORT std::uint32_t CDAPI_GetVersion(void)
{
	return CDAPI_VERSION;
}

CDAPI_EXPORT std::uint32_t CDAPI_GetSnapshot(std::uint32_t actorRefID, void* output, std::uint32_t outputSize)
{
	if (!output || outputSize < sizeof(CDAPI_SnapshotV1)) {
		return 0;
	}
	CDAPI_SnapshotV1 snap{};
	if (!Canine::Drives::ApiSnapshot(actorRefID, snap)) {
		return 0;
	}
	std::memcpy(output, &snap, sizeof(snap));
	return 1;
}

CDAPI_EXPORT std::uint32_t CDAPI_GetTravel(std::uint32_t actorRefID, void* output, std::uint32_t outputSize)
{
	if (!output || outputSize < sizeof(CDAPI_TravelV1)) {
		return 0;
	}
	CDAPI_TravelV1 travel{};
	if (!Canine::RunOff::ApiTravel(actorRefID, travel)) {
		return 0;
	}
	std::memcpy(output, &travel, sizeof(travel));
	return 1;
}

CDAPI_EXPORT std::uint32_t CDAPI_RequestReturn(std::uint32_t actorRefID)
{
	return Canine::RunOff::ApiRequestReturn(actorRefID) ? 1u : 0u;
}

CDAPI_EXPORT std::uint32_t CDAPI_RequestTravel(std::uint32_t actorRefID, std::uint32_t targetRefID, const char* placeName)
{
	return Canine::RunOff::ApiRequestTravel(actorRefID, targetRefID, placeName) ? 1u : 0u;
}


CDAPI_EXPORT std::uint32_t CDAPI_StartLead(std::uint32_t actorRefID, std::uint32_t targetRefID, float radius, const char* description, std::uint32_t flags)
{
	return Canine::Errand::ApiStartLead(actorRefID, targetRefID, radius, description, flags);
}

CDAPI_EXPORT std::uint32_t CDAPI_StartFetchSphere(std::uint32_t actorRefID, std::uint32_t flags)
{
	return Canine::Errand::ApiStartFetchSphere(actorRefID, flags);
}

CDAPI_EXPORT std::uint32_t CDAPI_CancelErrand(std::uint32_t actorRefID, std::uint32_t errandID)
{
	return Canine::Errand::ApiCancel(actorRefID, errandID) ? 1u : 0u;
}

CDAPI_EXPORT std::uint32_t CDAPI_GetErrand(std::uint32_t actorRefID, void* output, std::uint32_t outputSize)
{
	if (!output || outputSize < sizeof(CDAPI_ErrandV1)) {
		return 0;
	}
	CDAPI_ErrandV1 errand{};
	if (!Canine::Errand::ApiGet(actorRefID, errand)) {
		return 0;
	}
	std::memcpy(output, &errand, sizeof(errand));
	return 1;
}

CDAPI_EXPORT std::uint32_t CDAPI_GetSphere(void* output, std::uint32_t outputSize)
{
	if (!output || outputSize < sizeof(CDAPI_SphereV1)) {
		return 0;
	}
	CDAPI_SphereV1 sphere{};
	if (!Canine::Sphere::ApiGet(sphere)) {
		return 0;
	}
	std::memcpy(output, &sphere, sizeof(sphere));
	return 1;
}

CDAPI_EXPORT std::uint32_t CDAPI_PlaceSphere(std::uint32_t holderRefID)
{
	return Canine::Errand::ApiPlaceSphere(holderRefID) ? 1u : 0u;
}

}
