// The ES readback pixel-layout rule (issues #3, #87): RGBA rows read from an
// ES context are converted in place to the premultiplied A8R8G8B8 upload order
// by swapping each pixel's red and blue bytes, respecting a possible row pitch.
#include <QtTest>

#include <cstdint>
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
        swapRedBlueInPlace(pixels.data(), 4 * 2, 2, 1);
        QCOMPARE(pixels, (std::vector<unsigned char>{3, 2, 1, 4, 7, 6, 5, 8}));
    }

    void rowPitchPaddingIsLeftUntouched() const
    {
        // 2 pixels per row (8 bytes) in a 12-byte pitch; the 4 padding bytes of
        // each row carry a sentinel that must survive.
        std::vector<unsigned char> pixels{1, 2,  3,  4,  5,  6,  7,  8,  0xEE, 0xEE, 0xEE, 0xEE,
                                          9, 10, 11, 12, 13, 14, 15, 16, 0xDD, 0xDD, 0xDD, 0xDD};
        swapRedBlueInPlace(pixels.data(), 12, 2, 2);
        QCOMPARE(pixels, (std::vector<unsigned char>{3,  2,  1, 4,  7,  6,  5,  8,  0xEE, 0xEE, 0xEE, 0xEE,
                                                     11, 10, 9, 12, 15, 14, 13, 16, 0xDD, 0xDD, 0xDD, 0xDD}));
    }

    void zeroDimensionsAreANoOp() const
    {
        std::vector<unsigned char> pixels{1, 2, 3, 4};
        swapRedBlueInPlace(pixels.data(), 8, 0, 2);
        QCOMPARE(pixels, (std::vector<unsigned char>{1, 2, 3, 4}));
        swapRedBlueInPlace(pixels.data(), 8, 2, 0);
        QCOMPARE(pixels, (std::vector<unsigned char>{1, 2, 3, 4}));
    }
};

QTEST_APPLESS_MAIN(TestPixelLayout)
#include "test_pixel_layout.moc"
