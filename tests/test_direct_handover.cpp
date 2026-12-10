// The layout-handover state machine of the direct render path (issue #31).
//
// Qt Quick draws into the Ogre texture's own VkImage while Ogre samples it, so the two
// sides need one layout transition in each direction per frame, and every one of them is
// built from this machine's record of where the image currently is. A record that drifts
// is what the review findings on PR #72 were about: a failed submit must not make the next
// barrier name a layout the image is not in. The transitions themselves cannot be tested
// without a GPU, so this covers the decisions that feed them.
#include <QtTest>

#include <cstdint>
#include <optional>

#include "DirectHandover.h"

namespace
{
    // Opaque stand-ins for the backend's VkImage handles: the helper never uses them as
    // addresses, only as identities. Zero is VK_NULL_HANDLE / a rejected candidate.
    constexpr std::uintptr_t kImage = 0x1000;
    constexpr std::uintptr_t kOtherImage = 0x2000;
} // namespace

class TestDirectHandover : public QObject
{
    Q_OBJECT

private slots:
    void freshImageStartsWithAnUnknownLayout() const
    {
        DirectHandover handover;
        handover.describeImage(kImage);

        // A new Ogre texture's initialization transition is recorded, not submitted, and
        // the component cannot submit it, so the first step must not claim to know the
        // image's old layout - it starts from VK_IMAGE_LAYOUT_UNDEFINED instead.
        const auto step = handover.prepareStep();
        QVERIFY(step.has_value());
        QCOMPARE(*step, (HandoverStep{ImageHalf::Sampler, ImageHalf::SceneGraph, true}));
        QCOMPARE(handover.currentHalf(), ImageHalf::Sampler); // unchanged until submitted
    }

    void prepareIsSkippedWhenTheImageIsAlreadyDrawable() const
    {
        DirectHandover handover;
        handover.describeImage(kImage);
        handover.stepDone(*handover.prepareStep());

        // Already where the scene graph expects it: the frame can render without a step.
        QCOMPARE(handover.prepareStep(), std::nullopt);
        QCOMPARE(handover.currentHalf(), ImageHalf::SceneGraph);
    }

    void aFailedPrepareIsRetriedExactlyAsItFailed() const
    {
        DirectHandover handover;
        handover.describeImage(kImage);
        const auto first = handover.prepareStep();
        QVERIFY(first.has_value());
        // (submit fails: nothing is committed)

        // The retry has to be identical, including the unknown source layout: the image
        // is still the fresh one and its first step never landed.
        QCOMPARE(handover.prepareStep(), first);
        QCOMPARE(handover.finalizeStep(), std::nullopt); // nothing was drawn into it
    }

    void aFailedFinalizeKeepsTheRetryOnTheReverseStep() const
    {
        DirectHandover handover;
        handover.describeImage(kImage);
        handover.stepDone(*handover.prepareStep());

        auto reverse = handover.finalizeStep();
        QVERIFY(reverse.has_value());
        QCOMPARE(*reverse, (HandoverStep{ImageHalf::SceneGraph, ImageHalf::Sampler, false}));
        // (submit fails: the render pass really did leave the image drawable, so the
        // record stays there)

        // The next frame must not run the forward step again - the image is already
        // drawable - and still owes the reverse one. Without this, the pair drifts and
        // later barriers name a layout the image is not in.
        QCOMPARE(handover.prepareStep(), std::nullopt);
        QCOMPARE(handover.finalizeStep(), reverse);
    }

    void handoverAlternatesOncePerFrame() const
    {
        DirectHandover handover;
        handover.describeImage(kImage);
        ImageHalf expected = ImageHalf::Sampler;
        for (int frame = 0; frame < 4; ++frame)
        {
            const auto forward = handover.prepareStep();
            QVERIFY(forward.has_value());
            QCOMPARE(forward->from, expected);
            QCOMPARE(forward->to, ImageHalf::SceneGraph);
            handover.stepDone(*forward);

            const auto back = handover.finalizeStep();
            QVERIFY(back.has_value());
            QCOMPARE(back->from, ImageHalf::SceneGraph);
            QCOMPARE(back->to, ImageHalf::Sampler);
            handover.stepDone(*back);

            expected = ImageHalf::Sampler;
            QCOMPARE(handover.finalizeStep(), std::nullopt); // exactly one per frame
        }
        // Only the very first step of the image may claim an unknown layout.
        QCOMPARE(handover.prepareStep()->fromUnknown, false);
    }

    void reDescribingTheSameImageKeepsTheRecord() const
    {
        DirectHandover handover;
        handover.describeImage(kImage);
        handover.stepDone(*handover.prepareStep());

        // The resize rollback re-describes the image it already tracks after a handover
        // failure left it drawable. Resetting the record to the sampler's half there
        // would make the next barrier start from a layout the image is not in.
        handover.describeImage(kImage);
        QCOMPARE(handover.currentHalf(), ImageHalf::SceneGraph);
        QCOMPARE(handover.prepareStep(), std::nullopt); // no forward step is due
        QCOMPARE(handover.finalizeStep(),
                 (std::optional<HandoverStep>{HandoverStep{ImageHalf::SceneGraph, ImageHalf::Sampler, false}}));
    }

    void aRejectedReplacementKeepsTheRecord() const
    {
        DirectHandover handover;
        handover.describeImage(kImage);
        handover.stepDone(*handover.prepareStep()); // drawable; the reverse step is owed

        // A candidate the backend could not share is rejected before the scene graph's
        // target changes. It must not disturb the record: the caller rolls back to this
        // same image, and the owed reverse barrier is still the next step.
        handover.describeImage(0);
        QCOMPARE(handover.currentHalf(), ImageHalf::SceneGraph);
        QCOMPARE(handover.prepareStep(), std::nullopt);
        QCOMPARE(handover.finalizeStep(),
                 (std::optional<HandoverStep>{HandoverStep{ImageHalf::SceneGraph, ImageHalf::Sampler, false}}));

        // resizeDirect() then puts the scene graph's target back on the old image: that
        // re-description must not turn the owed reverse step into a fresh forward one.
        handover.describeImage(kImage);
        QCOMPARE(handover.currentHalf(), ImageHalf::SceneGraph);
        QCOMPARE(handover.prepareStep(), std::nullopt);
        QCOMPARE(handover.finalizeStep(),
                 (std::optional<HandoverStep>{HandoverStep{ImageHalf::SceneGraph, ImageHalf::Sampler, false}}));
    }

    void aNewImageAlwaysStartsFromTheSamplerHalf() const
    {
        DirectHandover handover;
        handover.describeImage(kImage);
        handover.stepDone(*handover.prepareStep()); // drawable, e.g. mid-frame

        handover.describeImage(kOtherImage); // a resize took a new VkImage
        QCOMPARE(handover.currentHalf(), ImageHalf::Sampler);
        QCOMPARE(handover.prepareStep()->fromUnknown, true);
    }
};

QTEST_GUILESS_MAIN(TestDirectHandover)
#include "test_direct_handover.moc"
