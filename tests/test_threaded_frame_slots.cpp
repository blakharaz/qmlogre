// CPU storage behind the threaded GL readback handover (issue #94).
// The GL objects stay in the backend; this suite checks the part that can be
// verified without a display or GPU: slot ownership, payload lifetime and the
// monotonic identities inherited from ThreadedHandover.
#include <QtTest>

#include <array>
#include <atomic>
#include <cstring>
#include <thread>

#include "ThreadedFrameSlots.h"

class TestThreadedFrameSlots : public QObject
{
    Q_OBJECT

private slots:
    void publishesAndReadsAPayload() const
    {
        ThreadedFrameSlots frameSlots(2);
        frameSlots.resize(2, 1);
        const auto token = frameSlots.acquireForWriting();
        QVERIFY(token.has_value());
        const std::array<uchar, 8> pixels{1, 2, 3, 4, 5, 6, 7, 8};
        QImage source(2, 1, QImage::Format_ARGB32_Premultiplied);
        std::memcpy(source.bits(), pixels.data(), pixels.size());
        QVERIFY(frameSlots.write(*token, source));
        QVERIFY(frameSlots.publish(*token));

        const auto frame = frameSlots.claimNewest();
        QVERIFY(frame.has_value());
        const QImage image = frameSlots.copy(*frame);
        QCOMPARE(image.size(), QSize(2, 1));
        QCOMPARE(image.format(), QImage::Format_ARGB32_Premultiplied);
        QVERIFY(image.constBits());
        QCOMPARE(std::memcmp(image.constBits(), pixels.data(), pixels.size()), 0);
        QVERIFY(frameSlots.complete(*frame));
        QVERIFY(!frameSlots.copy(*frame).constBits());
    }

    void flowControlKeepsPublishedSlotsBusy() const
    {
        ThreadedFrameSlots frameSlots(2);
        frameSlots.resize(1, 1);
        const auto first = frameSlots.acquireForWriting();
        const auto second = frameSlots.acquireForWriting();
        QVERIFY(first.has_value() && second.has_value());
        QVERIFY(frameSlots.publish(*first));
        QVERIFY(frameSlots.publish(*second));
        QVERIFY(!frameSlots.acquireForWriting().has_value());
        QCOMPARE(frameSlots.inFlight(), 2);

        const auto claimed = frameSlots.claimNewest();
        QVERIFY(claimed.has_value());
        QVERIFY(frameSlots.complete(*claimed));
        QVERIFY(frameSlots.acquireForWriting().has_value());
    }

    void resizeDoesNotRewindSequenceOrReviveTokens() const
    {
        ThreadedFrameSlots frameSlots(1);
        frameSlots.resize(1, 1);
        const auto stale = frameSlots.acquireForWriting();
        QVERIFY(stale.has_value());
        QVERIFY(frameSlots.publish(*stale));
        QCOMPARE(frameSlots.lastPublishedSequence(), std::uint64_t(1));

        frameSlots.resize(2, 1);
        QCOMPARE(frameSlots.lastPublishedSequence(), std::uint64_t(1));
        const auto fresh = frameSlots.acquireForWriting();
        QVERIFY(fresh.has_value());
        QVERIFY(!frameSlots.publish(*stale));
        QVERIFY(frameSlots.publish(*fresh));
        QCOMPARE(frameSlots.lastPublishedSequence(), std::uint64_t(2));
    }

    void aClaimedPayloadCannotBeReadThroughAStaleIdentity() const
    {
        ThreadedFrameSlots frameSlots(1);
        frameSlots.resize(1, 1);
        const auto token = frameSlots.acquireForWriting();
        QVERIFY(token.has_value());
        QVERIFY(frameSlots.publish(*token));
        const auto frame = frameSlots.claimNewest();
        QVERIFY(frame.has_value());
        QVERIFY(!frameSlots.copy(HandoverFrame{frame->slot, frame->sequence + 1, frame->stamp}).constBits());
        QVERIFY(frameSlots.complete(*frame));
        QVERIFY(!frameSlots.complete(*frame));
    }

    void abortReturnsAnUnwrittenSlot() const
    {
        ThreadedFrameSlots frameSlots(1);
        frameSlots.resize(1, 1);
        const auto token = frameSlots.acquireForWriting();
        QVERIFY(token.has_value());
        QVERIFY(frameSlots.abort(*token));
        QCOMPARE(frameSlots.lastPublishedSequence(), std::uint64_t(0));
        QVERIFY(frameSlots.acquireForWriting().has_value());
    }

    void copiedPayloadSurvivesResizeDuringHandover() const
    {
        ThreadedFrameSlots frameSlots(1);
        frameSlots.resize(2, 1);
        const auto token = frameSlots.acquireForWriting();
        QVERIFY(token.has_value());
        QImage source(2, 1, QImage::Format_ARGB32_Premultiplied);
        source.fill(QColor(4, 3, 2, 4));
        QVERIFY(frameSlots.write(*token, source));
        QVERIFY(frameSlots.publish(*token));

        const auto frame = frameSlots.claimNewest();
        QVERIFY(frame.has_value());
        const QImage copied = frameSlots.copy(*frame);
        QVERIFY(!copied.isNull());

        // Resizing while the consumer holds the old identity must not revive or
        // reallocate the payload backing an already copied frame.
        frameSlots.resize(4, 1);
        QCOMPARE(copied.size(), QSize(2, 1));
        QVERIFY(copied.constBits());
        QCOMPARE(std::memcmp(copied.constBits(), source.constBits(), size_t(source.sizeInBytes())), 0);
        QVERIFY(!frameSlots.complete(*frame));
    }

    void concurrentProducerConsumerKeepsPayloadsCoherent() const
    {
        // The backend's real split: the worker fills a slot and publishes, the
        // scene thread claims, copies and completes. Resize reallocation is out
        // of scope here; the shared slot buffers and phase records must stay
        // synchronized without a torn payload or a lost completion (issue #101).
        constexpr int frames = 5000;
        ThreadedFrameSlots frameSlots(2);
        frameSlots.resize(16, 8);
        std::atomic<bool> producerDone{false};
        std::atomic<int> failures{0};
        std::atomic<int> published{0};
        std::atomic<int> completed{0};

        std::jthread producer(
            [&]
            {
                for (int i = 0; i < frames; ++i)
                {
                    QImage source(16, 8, QImage::Format_ARGB32_Premultiplied);
                    source.fill(QColor((i * 37) % 256, (i * 17) % 256, (i * 7) % 256));
                    std::optional<AcquireToken> token;
                    while (!(token = frameSlots.acquireForWriting()).has_value())
                        std::this_thread::yield();
                    if (!frameSlots.write(*token, source))
                    {
                        ++failures;
                        frameSlots.abort(*token);
                        continue;
                    }
                    if (!frameSlots.publish(*token))
                    {
                        ++failures;
                        frameSlots.abort(*token);
                        continue;
                    }
                    ++published;
                }
                producerDone.store(true);
            });
        std::jthread consumer(
            [&]
            {
                std::uint64_t lastSequence = 0;
                const auto consume = [&](const HandoverFrame& frame)
                {
                    if (frame.sequence <= lastSequence)
                        ++failures;
                    lastSequence = frame.sequence;
                    const QImage image = frameSlots.copy(frame);
                    if (image.isNull() || image.size() != QSize(16, 8) ||
                        image.format() != QImage::Format_ARGB32_Premultiplied)
                    {
                        ++failures;
                    }
                    else
                    {
                        const auto* pixels = reinterpret_cast<const QRgb*>(image.constBits());
                        const QRgb expected = pixels[0];
                        for (qsizetype p = 1; p < image.width() * image.height(); ++p)
                        {
                            if (pixels[p] != expected)
                            {
                                ++failures;
                                break;
                            }
                        }
                    }
                    if (frameSlots.complete(frame))
                        ++completed;
                    else
                        ++failures;
                };
                while (true)
                {
                    auto frame = frameSlots.claimNewest();
                    if (!frame)
                    {
                        if (!producerDone.load())
                        {
                            std::this_thread::yield();
                            continue;
                        }
                        // Re-check after observing producerDone: the last publish
                        // may have landed between the first claim and the flag load.
                        frame = frameSlots.claimNewest();
                        if (!frame)
                            break;
                    }
                    consume(*frame);
                }
            });
        producer.join();
        consumer.join();

        QCOMPARE(failures.load(), 0);
        QCOMPARE(frameSlots.inFlight(), 0);
        QCOMPARE(frameSlots.lastPublishedSequence(), std::uint64_t(published.load()));
        QCOMPARE(frameSlots.droppedFrames(), published.load() - completed.load());
    }

    void resizeRejectsAnInFlightProducer() const
    {
        ThreadedFrameSlots frameSlots(1);
        frameSlots.resize(2, 1);
        const auto token = frameSlots.acquireForWriting();
        QVERIFY(token.has_value());
        QImage source(2, 1, QImage::Format_ARGB32_Premultiplied);
        source.fill(Qt::white);

        frameSlots.resize(4, 1);
        QVERIFY(!frameSlots.write(*token, source));
        QVERIFY(!frameSlots.publish(*token));
        QVERIFY(frameSlots.acquireForWriting().has_value());
    }
};

QTEST_APPLESS_MAIN(TestThreadedFrameSlots)
#include "test_threaded_frame_slots.moc"
