// The ES readback pixel-layout rule (issues #3, #87): RGBA rows read from an
// ES context are converted in place to the premultiplied A8R8G8B8 upload order
// by swapping each pixel's red and blue bytes, respecting a possible row pitch.
// The helper owns the size contract: it describes the frame with (pitch, w, h)
// over the locked region's span and checks the extent before touching a byte
// (Safe C++ scope, issue #106 - no raw pointer walks, no unchecked indexing).
#include <QtTest>

#include <cstdint>
#include <limits>
#include <span>
#include <vector>

#include "PixelLayout.h"

class TestPixelLayout : public QObject
{
    Q_OBJECT

private slots:
    void swapsRedAndBlueInPackedRows() const
    {
        // Two RGBA pixels: (R=1,G=2,B=3,A=4), (R=5,G=6,B=7,A=8) -> B,G,R,A.
        std::vector<unsigned char> pixels{1, 2, 3, 4, 5, 6, 7, 8};
        QVERIFY(swapRedBlueInPlace(pixels, 4 * 2, 2, 1));
        QCOMPARE(pixels, (std::vector<unsigned char>{3, 2, 1, 4, 7, 6, 5, 8}));
    }

    void rowPitchPaddingIsLeftUntouched() const
    {
        // 2 pixels per row (8 bytes) in a 12-byte pitch; the 4 padding bytes of
        // each row carry a sentinel that must survive.
        std::vector<unsigned char> pixels{1, 2,  3,  4,  5,  6,  7,  8,  0xEE, 0xEE, 0xEE, 0xEE,
                                          9, 10, 11, 12, 13, 14, 15, 16, 0xDD, 0xDD, 0xDD, 0xDD};
        QVERIFY(swapRedBlueInPlace(pixels, 12, 2, 2));
        QCOMPARE(pixels, (std::vector<unsigned char>{3,  2,  1, 4,  7,  6,  5,  8,  0xEE, 0xEE, 0xEE, 0xEE,
                                                     11, 10, 9, 12, 15, 14, 13, 16, 0xDD, 0xDD, 0xDD, 0xDD}));
    }

    void zeroDimensionsAreANoOp() const
    {
        std::vector<unsigned char> pixels{1, 2, 3, 4};
        QVERIFY(swapRedBlueInPlace(pixels, 8, 0, 2));
        QCOMPARE(pixels, (std::vector<unsigned char>{1, 2, 3, 4}));
        QVERIFY(swapRedBlueInPlace(pixels, 8, 2, 0));
        QCOMPARE(pixels, (std::vector<unsigned char>{1, 2, 3, 4}));
    }

    void rejectsFramesThatDoNotFitTheLockedRegion() const
    {
        std::vector<unsigned char> pixels{1, 2, 3, 4};
        // A 2x2 frame at pitch 12 needs 12 + 8 = 20 bytes; only 4 exist.
        QVERIFY(!swapRedBlueInPlace(pixels, 12, 2, 2));
        // A pitch narrower than one frame row would overlap rows.
        QVERIFY(!swapRedBlueInPlace(pixels, 3, 1, 1));
        // Negative dimensions are rejected, not wrapped.
        QVERIFY(!swapRedBlueInPlace(pixels, 4, -1, 1));
        QVERIFY(!swapRedBlueInPlace(pixels, 4, 1, -1));
        // A pitch whose row-offset product would wrap size_t is rejected.
        QVERIFY(!swapRedBlueInPlace(pixels, std::numeric_limits<std::size_t>::max() - 3, 1, 3));
        // Every rejection left the region untouched.
        QCOMPARE(pixels, (std::vector<unsigned char>{1, 2, 3, 4}));
    }
};

QTEST_APPLESS_MAIN(TestPixelLayout)
#include "test_pixel_layout.moc"
