#pragma once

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

    friend bool operator==(const HandoverStep& lhs, const HandoverStep& rhs)
    {
        return lhs.from == rhs.from && lhs.to == rhs.to && lhs.fromUnknown == rhs.fromUnknown;
    }
};

/// The state behind those two steps: which half is current, and which half-step of the
/// frame is due next. Nothing here submits anything - the backend maps a Step onto the
/// driver's layout/access/stage values and commits only when the submit succeeded, which
/// is what keeps the record truthful after a failure (the tests spell out the cases).
class DirectHandover
{
public:
    /// Starts tracking a different image. A new image is in the sampled half when the
    /// scene starts using it and has no step behind it yet.
    void trackFreshImage()
    {
        mHalf = ImageHalf::Sampler;
        mFirst = true;
    }

    /// The same image was described again (a resize rolled back to it after a failed
    /// handover). The record stays: the image is where the last successful step left it,
    /// and no queue wait changes that - only a transition does.
    void retargetSameImage()
    {
    }

    /// The forward half (sampled -> drawable), or nullopt when the image is already
    /// where the scene graph expects it.
    std::optional<HandoverStep> prepareStep() const
    {
        if (mHalf == ImageHalf::SceneGraph)
            return std::nullopt;
        return HandoverStep{mHalf, ImageHalf::SceneGraph, mFirst};
    }

    /// The reverse half (drawable -> sampled), or nullopt when the scene graph never
    /// drew into the image, so there is nothing to hand back.
    std::optional<HandoverStep> finalizeStep() const
    {
        if (mHalf == ImageHalf::Sampler)
            return std::nullopt;
        return HandoverStep{ImageHalf::SceneGraph, ImageHalf::Sampler, false};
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
    ImageHalf mHalf = ImageHalf::Sampler;
    bool mFirst = true;
};
