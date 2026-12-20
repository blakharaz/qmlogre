#pragma once

#include <string>
#include <utility>
#include <vector>

/// Failure-path rules of QmlRenderTarget's direct texture lifecycle, free of Ogre
/// types so the decisions can be tested headless (issue #97 findings 4/5).

/// True when a frame both drew and was handed over. Anything less leaves the
/// previous frame on screen and is not counted; the caller keeps the target dirty
/// so the next pump tick retries from where the backend failed.
inline bool overlayFrameProduced(bool drew, bool handedOver)
{
    return drew && handedOver;
}

/// Marks `name` as superseded by a resize. The old Ogre texture has to stay
/// registered: the scene graph may still hold a render target built on its image
/// until a frame rendered through the replacement was handed over. Empty names
/// (no previous texture) are ignored.
inline void retireSupersededTexture(std::vector<std::string>& pending, std::string name)
{
    if (!name.empty())
        pending.push_back(std::move(name));
}

/// True when a failed frame left retired textures pending and the retry frame
/// just succeeded: the caller drains the shared queue and frees them. A failed
/// retry keeps them pending; no pending texture means no wait is needed.
inline bool pumpRetryReleasesRetiredTextures(bool direct, bool frameProduced, bool hasRetired)
{
    return direct && frameProduced && hasRetired;
}

/// The pending names that may now be freed. Only a handed-over frame lets the
/// scene graph release its reference to the old target; on a failed frame the
/// whole pending set stays for the next attempt.
inline std::vector<std::string> releasableTexturesAfterFrame(std::vector<std::string>& pending, bool handedOver)
{
    if (!handedOver)
        return {};
    std::vector<std::string> releasable;
    releasable.swap(pending);
    return releasable;
}

/// Everything still pending, for teardown when no further frame will run.
inline std::vector<std::string> takePendingTextures(std::vector<std::string>& pending)
{
    std::vector<std::string> all;
    all.swap(pending);
    return all;
}
