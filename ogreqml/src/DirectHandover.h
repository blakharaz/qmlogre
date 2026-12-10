#pragma once

#include <cstdint>
#include <optional>

/// Which half of the layout ping-pong the shared image is in.
///
/// Direct mode gives one VkImage to two users: Qt Quick's render pass draws into it as a
/// color attachment, Ogre's sampler reads it as a texture. Each side binds it in its own
/// layout, so a frame is a pair of transitions - one before Qt draws, one before Ogre
/// samples - and every transition has to name the layout the image is really in. This is
/// the record of that, kept free of driver types so the decisions can be tested headless.
enum class ImageHalf
{
    Sampler,    ///< VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL - where Ogre samples it
    SceneGraph, ///< VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL - where Qt draws into it
};

/// One layout transition that is due.
struct HandoverStep
{
    ImageHalf from{};
    ImageHalf to{};
    /// True when this is the image's first step: its layout cannot be known here, because
    /// Ogre records a new texture's initialization transition without submitting it and
    /// this component cannot submit the scene's command buffer. The driver call then uses
    /// VK_IMAGE_LAYOUT_UNDEFINED as the source instead of the half named in `from`.
    bool fromUnknown = false;

    bool operator==(const HandoverStep&) const = default;
};

/// The state behind those two steps: which half is current, and which half-step of the
/// frame is due next. Nothing here submits anything - the backend maps a Step onto the
/// driver's layout/access/stage values and commits only when the submit succeeded, which
/// is what keeps the record truthful after a failure (the tests spell out the cases).
class DirectHandover
{
public:
    /// Re-describe the image the backend is about to hand to the scene graph. `identity`
    /// is the backend's VkImage cast to an opaque token; zero means the candidate was
    /// rejected, so no target changed. A token not seen before starts a fresh record;
    /// a known token and a rejection both keep it - a resize rollback re-describes the
    /// old image with the record it already had, and only a submitted transition (not a
    /// description, and not a queue wait) changes the image's layout.
    void describeImage(std::uintptr_t identity)
    {
        if (identity == 0 || identity == mIdentity)
            return; // nothing was accepted, or the record still describes this image
        mIdentity = identity;
        trackFreshImage();
    }

    /// The forward half (sampled -> drawable), or nullopt when the image is already
    /// where the scene graph expects it.
    std::optional<HandoverStep> prepareStep() const
    {
        using enum ImageHalf;
        if (mHalf == SceneGraph)
            return std::nullopt;
        return HandoverStep{mHalf, SceneGraph, mFirst};
    }

    /// The reverse half (drawable -> sampled), or nullopt when the scene graph never
    /// drew into the image, so there is nothing to hand back.
    std::optional<HandoverStep> finalizeStep() const
    {
        using enum ImageHalf;
        if (mHalf == Sampler)
            return std::nullopt;
        return HandoverStep{SceneGraph, Sampler, false};
    }

    /// Commit a step the driver accepted. Never called for a failed submit: the record
    /// then keeps describing the layout the image is actually in, and the next frame
    /// retries the same step from there.
    void stepDone(const HandoverStep& step)
    {
        mHalf = step.to;
        mFirst = false;
    }

    ImageHalf currentHalf() const
    {
        return mHalf;
    }

private:
    /// A new image is in the sampled half when the scene starts using it and has no step
    /// behind it yet. Only describeImage() decides that an image is new.
    void trackFreshImage()
    {
        mHalf = ImageHalf::Sampler;
        mFirst = true;
    }

    std::uintptr_t mIdentity = 0;
    ImageHalf mHalf = ImageHalf::Sampler;
    bool mFirst = true;
};
