#pragma once

#include "ThreadedHandover.h"

#include <QByteArray>
#include <QImage>

#include <cstring>
#include <mutex>
#include <optional>
#include <vector>

/// CPU storage for the frames crossing from the GL worker to the scene thread.
///
/// The producer acquires a slot, copies a QImage into its QByteArray and publishes
/// the exact acquisition token. The consumer claims the newest published frame,
/// copies its pixels into an owning QImage and completes the slot after the Ogre
/// upload. Both copies hold the mutex for their whole duration, so resize() cannot
/// reallocate a buffer while either side is using it. A copied image remains valid
/// after a later resize; the frame identity itself does not, and complete() then
/// correctly rejects it. Resize drops all old phases/buffers while preserving the
/// sequence number.
class ThreadedFrameSlots
{
public:
    explicit ThreadedFrameSlots(int slotCount = 2) : flow_(slotCount), buffers_(std::size_t(flow_.slotCount()))
    {
    }

    ThreadedFrameSlots(const ThreadedFrameSlots&) = delete;
    ThreadedFrameSlots& operator=(const ThreadedFrameSlots&) = delete;

    /// Reallocates every slot for a w x h ARGB32 premultiplied frame and drops
    /// old handover phases. Sequence numbers deliberately survive the rebuild.
    void resize(int w, int h)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        flow_.setSlotCount(flow_.slotCount());
        width_ = w > 0 ? w : 0;
        height_ = h > 0 ? h : 0;
        buffers_.assign(std::size_t(flow_.slotCount()), QByteArray());
        if (width_ == 0 || height_ == 0)
            return;

        const qsizetype bytes = frameBytes();
        for (QByteArray& buffer : buffers_)
            buffer.resize(bytes);
    }

    std::optional<AcquireToken> acquireForWriting()
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return flow_.acquireForWriting();
    }

    /// Copies source into a live acquisition while holding the slot mutex. The
    /// source must be a tightly or pitch-compatible ARGB32 premultiplied image of
    /// the current frame size. False means the token is stale, the slot is not
    /// Producing, or the image cannot be represented by this slot; no borrowed
    /// pointer escapes, so a concurrent resize is safe.
    bool write(const AcquireToken& token, const QImage& source)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!isProducing(token) || source.isNull() || source.format() != QImage::Format_ARGB32_Premultiplied)
            return false;
        if (source.width() != width_ || source.height() != height_)
            return false;

        QByteArray& buffer = buffers_[std::size_t(token.slot)];
        const qsizetype rowBytes = qsizetype(width_) * 4;
        if (buffer.size() != frameBytes() || source.bytesPerLine() < rowBytes || !source.constBits())
            return false;
        for (int row = 0; row < height_; ++row)
            std::memcpy(buffer.data() + qsizetype(row) * rowBytes, source.constScanLine(row), size_t(rowBytes));
        return true;
    }

    bool publish(const AcquireToken& token)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!isProducing(token) || buffers_[std::size_t(token.slot)].size() != frameBytes())
            return false;
        return flow_.publish(token);
    }

    bool abort(const AcquireToken& token)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return flow_.abort(token);
    }

    std::optional<HandoverFrame> claimNewest()
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return flow_.claimNewest();
    }

    /// Returns an owning copy of the claimed slot. The copy is made while the
    /// mutex is held, so it remains valid even if resize() follows immediately.
    /// A stale identity or a missing frame-sized buffer returns a null image.
    QImage copy(const HandoverFrame& frame) const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!isConsuming(frame) || buffers_[std::size_t(frame.slot)].size() != frameBytes())
            return {};
        const QByteArray& buffer = buffers_[std::size_t(frame.slot)];
        const QImage view(reinterpret_cast<const uchar*>(buffer.constData()), width_, height_, width_ * 4,
                          QImage::Format_ARGB32_Premultiplied);
        return view.copy();
    }

    bool complete(const HandoverFrame& frame)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return flow_.complete(frame);
    }

    int slotCount() const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return flow_.slotCount();
    }

    int inFlight() const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return flow_.inFlight();
    }

    int droppedFrames() const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return flow_.droppedFrames();
    }

    std::uint64_t lastPublishedSequence() const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return flow_.lastPublishedSequence();
    }

private:
    qsizetype frameBytes() const
    {
        return width_ > 0 && height_ > 0 ? qsizetype(width_) * 4 * height_ : 0;
    }

    bool isProducing(const AcquireToken& token) const
    {
        if (token.slot < 0 || std::size_t(token.slot) >= buffers_.size())
            return false;
        const SlotRecord record = flow_.slot(token.slot);
        return record.phase == SlotPhase::Producing && record.stamp == token.stamp;
    }

    bool isConsuming(const HandoverFrame& frame) const
    {
        if (frame.slot < 0 || std::size_t(frame.slot) >= buffers_.size())
            return false;
        const SlotRecord record = flow_.slot(frame.slot);
        return record.phase == SlotPhase::Consuming && record.sequence == frame.sequence && record.stamp == frame.stamp;
    }

    mutable std::mutex mutex_;
    ThreadedHandover flow_;
    std::vector<QByteArray> buffers_;
    int width_ = 0;
    int height_ = 0;
};
