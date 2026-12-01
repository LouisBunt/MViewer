// Tests for the item browser's icons: the BLP decoder (BlpImage.cpp) and the cache that feeds
// the list (IconCache.cpp).
//
// The decoder reads bytes that come out of the game data, in online mode off a server. A wrong
// shift shows as an icon in the wrong colours; a missing size check is a read past the end of the
// buffer and shows as nothing at all, until the day it crashes. So every format is decoded from a
// file built here by hand, byte for byte, with the expected pixels worked out on paper -- and
// then the same files are cut short and filled with nonsense.
//
// The cache is checked for the things a list notices: nothing is read while painting, an icon
// the game does not have is asked for once and not on every repaint, the PNG on disk spares the
// second start the read, and the event loop gets its turn between two slow reads.
//
// No game data: every byte is made up. Needs a QGuiApplication for QPixmap; run with
// QT_QPA_PLATFORM=offscreen where there is no display.
//
//   icontest
//
// Exit code = number of failing checks, so a plain shell/CI check works.
#include <cstdint>
#include <cstdio>
#include <functional>
#include <initializer_list>

#include <QByteArray>
#include <QColor>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QHash>
#include <QImage>
#include <QList>
#include <QMetaObject>
#include <QPixmap>
#include <QString>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <QVector>
#include <QtGlobal>

#include "BlpImage.h"
#include "IconCache.h"

namespace {

int failures = 0;

#define CHECK(cond)                                                        \
  do {                                                                     \
    if (!(cond)) {                                                         \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);          \
      failures++;                                                          \
    }                                                                      \
  } while (0)

// --- building files -----------------------------------------------------------------------------

// The layout BlpImage.cpp reads; spelled out again on purpose, so that a slip there does not
// move the test along with it.
const int kHeaderBytes = 1172;      // 148 bytes of fields, then 256 palette entries
const int kMipOffsets = 20;
const int kMipSizes = 84;
const int kPaletteAt = 148;

enum { kEncPalette = 1, kEncDxt = 2, kEncBgra = 3 };

void put32(QByteArray& b, int at, uint32_t v)
{
  b[at] = char(v & 0xFF);
  b[at + 1] = char((v >> 8) & 0xFF);
  b[at + 2] = char((v >> 16) & 0xFF);
  b[at + 3] = char((v >> 24) & 0xFF);
}

QByteArray bytes(std::initializer_list<int> values)
{
  QByteArray b;
  for (int v : values)
    b.append(char(v));
  return b;
}

// A complete file: header, empty palette, and mip 0 straight after it.
QByteArray makeBlp(int encoding, int alphaDepth, int alphaEncoding, uint32_t w, uint32_t h,
                   const QByteArray& mip0)
{
  QByteArray b(kHeaderBytes, '\0');
  b[0] = 'B'; b[1] = 'L'; b[2] = 'P'; b[3] = '2';
  put32(b, 4, 1);
  b[8] = char(encoding);
  b[9] = char(alphaDepth);
  b[10] = char(alphaEncoding);
  b[11] = '\0';
  put32(b, 12, w);
  put32(b, 16, h);
  put32(b, kMipOffsets, uint32_t(kHeaderBytes));
  put32(b, kMipSizes, uint32_t(mip0.size()));
  b.append(mip0);
  return b;
}

// Palette entries are stored blue, green, red, alpha.
void setPalette(QByteArray& b, int index, int r, int g, int bl, int a)
{
  const int at = kPaletteAt + 4 * index;
  b[at] = char(bl);
  b[at + 1] = char(g);
  b[at + 2] = char(r);
  b[at + 3] = char(a);
}

uint32_t rgb565(int r5, int g6, int b5) { return uint32_t((r5 << 11) | (g6 << 5) | b5); }

// Two end colours, then sixteen 2-bit choices, the first pixel in the lowest bits.
QByteArray colourBlock(uint32_t c0, uint32_t c1, const int idx[16])
{
  uint32_t bits = 0;
  for (int i = 0; i < 16; ++i)
    bits |= uint32_t(idx[i] & 3) << (2 * i);
  QByteArray b(8, '\0');
  b[0] = char(c0 & 0xFF);
  b[1] = char((c0 >> 8) & 0xFF);
  b[2] = char(c1 & 0xFF);
  b[3] = char((c1 >> 8) & 0xFF);
  put32(b, 4, bits);
  return b;
}

QByteArray solidBlock(uint32_t c)
{
  const int zero[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
  return colourBlock(c, c, zero);
}

// DXT5's alpha half: two end values, then sixteen 3-bit choices.
QByteArray alphaBlock5(int a0, int a1, const int idx[16])
{
  uint64_t bits = 0;
  for (int i = 0; i < 16; ++i)
    bits |= uint64_t(idx[i] & 7) << (3 * i);
  QByteArray b(8, '\0');
  b[0] = char(a0);
  b[1] = char(a1);
  for (int i = 0; i < 6; ++i)
    b[2 + i] = char((bits >> (8 * i)) & 0xFF);
  return b;
}

const uint32_t kRed = 0xF800, kGreen = 0x07E0, kBlue = 0x001F, kWhite = 0xFFFF;

// Not symmetric about the diagonal: a decoder that swaps x and y fails on it.
const int kPattern[16] = {0, 1, 2, 3,
                          0, 0, 1, 1,
                          2, 2, 3, 3,
                          3, 2, 1, 0};

bool allPixels(const QImage& img, const int idx[16], const QRgb table[4])
{
  if (img.width() != 4 || img.height() != 4)
    return false;
  for (int i = 0; i < 16; ++i) {
    if (img.pixel(i % 4, i / 4) != table[idx[i]])
      return false;
  }
  return true;
}

// --- the decoder: formats -----------------------------------------------------------------------

void testDxt1()
{
  // First colour above the second: four colours, the two in between at thirds.
  {
    const QImage img = blp::decode(makeBlp(kEncDxt, 0, 0, 4, 4, colourBlock(kRed, kBlue, kPattern)));
    const QRgb table[4] = {qRgba(255, 0, 0, 255), qRgba(0, 0, 255, 255),
                           qRgba(170, 0, 85, 255), qRgba(85, 0, 170, 255)};
    CHECK(img.format() == QImage::Format_ARGB32);
    CHECK(allPixels(img, kPattern, table));
    CHECK(img.pixel(1, 0) == qRgba(0, 0, 255, 255));      // x runs along the row ...
    CHECK(img.pixel(0, 1) == qRgba(255, 0, 0, 255));      // ... and y down the rows
  }

  // First colour not above the second: three colours, and the fourth choice is a hole. The dark
  // end colour is 16/32/8 of 31/63/31: five and six bits widened by repeating the top bits.
  const QByteArray punched = colourBlock(rgb565(16, 32, 8), kWhite, kPattern);
  {
    const QImage img = blp::decode(makeBlp(kEncDxt, 1, 0, 4, 4, punched));
    const QRgb table[4] = {qRgba(132, 130, 66, 255), qRgba(255, 255, 255, 255),
                           qRgba(193, 192, 160, 255), qRgba(0, 0, 0, 0)};
    CHECK(allPixels(img, kPattern, table));
  }
  // The same block in a file that declares no alpha: the hole is black, not see-through.
  {
    const QImage img = blp::decode(makeBlp(kEncDxt, 0, 0, 4, 4, punched));
    const QRgb table[4] = {qRgba(132, 130, 66, 255), qRgba(255, 255, 255, 255),
                           qRgba(193, 192, 160, 255), qRgba(0, 0, 0, 255)};
    CHECK(allPixels(img, kPattern, table));
  }

  // Both end colours the same is "not above" as well: the fourth choice is still the hole. A
  // flat area with one pixel punched out is stored like this.
  const QByteArray flat = colourBlock(kRed, kRed, kPattern);
  {
    const QImage img = blp::decode(makeBlp(kEncDxt, 1, 0, 4, 4, flat));
    const QRgb table[4] = {qRgba(255, 0, 0, 255), qRgba(255, 0, 0, 255),
                           qRgba(255, 0, 0, 255), qRgba(0, 0, 0, 0)};
    CHECK(allPixels(img, kPattern, table));
  }
  {
    const QImage img = blp::decode(makeBlp(kEncDxt, 0, 0, 4, 4, flat));
    const QRgb table[4] = {qRgba(255, 0, 0, 255), qRgba(255, 0, 0, 255),
                           qRgba(255, 0, 0, 255), qRgba(0, 0, 0, 255)};
    CHECK(allPixels(img, kPattern, table));
  }

  // One bit of alpha is DXT1 whatever the third attribute byte says: eight bytes are a whole
  // block here, and half of one in the other two formats.
  CHECK(!blp::decode(makeBlp(kEncDxt, 1, 0, 4, 4, punched)).isNull());
  CHECK(blp::decode(makeBlp(kEncDxt, 1, 7, 4, 4, punched)) == blp::decode(makeBlp(kEncDxt, 1, 0, 4, 4, punched)));
  CHECK(blp::decode(makeBlp(kEncDxt, 1, 1, 4, 4, punched)) == blp::decode(makeBlp(kEncDxt, 1, 0, 4, 4, punched)));
}

void testDxt3()
{
  // Sixteen 4-bit alphas, 0 to 15 in pixel order, low nibble first.
  const QByteArray alpha = bytes({0x10, 0x32, 0x54, 0x76, 0x98, 0xBA, 0xDC, 0xFE});
  // Blue before red is "first not above second". In DXT1 that means three colours and a hole;
  // here the block has its own alpha and stays at four colours.
  const QImage img = blp::decode(makeBlp(kEncDxt, 8, 1, 4, 4, alpha + colourBlock(kBlue, kRed, kPattern)));
  const int rgb[4][3] = {{0, 0, 255}, {255, 0, 0}, {85, 0, 170}, {170, 0, 85}};
  CHECK(img.width() == 4 && img.height() == 4);
  bool ok = !img.isNull();
  for (int i = 0; ok && i < 16; ++i) {
    const int* c = rgb[kPattern[i]];
    ok = img.pixel(i % 4, i / 4) == qRgba(c[0], c[1], c[2], i * 17);
  }
  CHECK(ok);
  CHECK(qAlpha(img.pixel(3, 3)) == 255);
  CHECK(qAlpha(img.pixel(0, 0)) == 0);
  CHECK(qAlpha(img.pixel(1, 0)) == 17);
  CHECK(qAlpha(img.pixel(0, 1)) == 68);

  // More than one alpha bit and encoding 0 or 1: the same pixels each time. Sixteen bytes would
  // also decode as two DXT1 blocks' worth, so "something came out" proves nothing here.
  const QByteArray mip = alpha + colourBlock(kBlue, kRed, kPattern);
  CHECK(blp::decode(makeBlp(kEncDxt, 4, 0, 4, 4, mip)) == img);
  CHECK(blp::decode(makeBlp(kEncDxt, 4, 1, 4, 4, mip)) == img);
  CHECK(blp::decode(makeBlp(kEncDxt, 8, 0, 4, 4, mip)) == img);
}

void testDxt5()
{
  const int idx[16] = {0, 1, 2, 3, 4, 5, 6, 7, 7, 6, 5, 4, 3, 2, 1, 0};
  const int zero[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
  const QByteArray colour = colourBlock(kGreen, kGreen, zero);

  // First alpha above the second: six steps in between.
  {
    const QImage img = blp::decode(makeBlp(kEncDxt, 8, 7, 4, 4, alphaBlock5(240, 16, idx) + colour));
    const int table[8] = {240, 16, 208, 176, 144, 112, 80, 48};
    bool ok = !img.isNull();
    for (int i = 0; ok && i < 16; ++i)
      ok = img.pixel(i % 4, i / 4) == qRgba(0, 255, 0, table[idx[i]]);
    CHECK(ok);
    // Encoding 7 names DXT5 for every alpha depth above one bit. Read as DXT3, the same sixteen
    // bytes give other alphas.
    CHECK(ok && blp::decode(makeBlp(kEncDxt, 4, 7, 4, 4, alphaBlock5(240, 16, idx) + colour)) == img);
  }
  // First alpha not above the second: four steps, then fully clear and fully solid.
  {
    const QImage img = blp::decode(makeBlp(kEncDxt, 8, 7, 4, 4, alphaBlock5(20, 220, idx) + colour));
    const int table[8] = {20, 220, 60, 100, 140, 180, 0, 255};
    bool ok = !img.isNull();
    for (int i = 0; ok && i < 16; ++i)
      ok = img.pixel(i % 4, i / 4) == qRgba(0, 255, 0, table[idx[i]]);
    CHECK(ok);
  }
  // The colour half keeps four colours whatever the order of its ends, as in DXT3.
  {
    const int flat[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    const QImage img = blp::decode(
      makeBlp(kEncDxt, 8, 7, 4, 4, alphaBlock5(255, 255, flat) + colourBlock(kBlue, kRed, kPattern)));
    const QRgb table[4] = {qRgba(0, 0, 255, 255), qRgba(255, 0, 0, 255),
                           qRgba(85, 0, 170, 255), qRgba(170, 0, 85, 255)};
    CHECK(allPixels(img, kPattern, table));
  }
}

void testBlockGrid()
{
  // Four blocks, each one colour: red and green on top, blue and white below.
  const QByteArray four = solidBlock(kRed) + solidBlock(kGreen) + solidBlock(kBlue) + solidBlock(kWhite);
  const QRgb red = qRgba(255, 0, 0, 255), green = qRgba(0, 255, 0, 255);
  const QRgb blue = qRgba(0, 0, 255, 255), white = qRgba(255, 255, 255, 255);
  {
    const QImage img = blp::decode(makeBlp(kEncDxt, 0, 0, 8, 8, four));
    CHECK(img.width() == 8 && img.height() == 8);
    CHECK(img.pixel(0, 0) == red && img.pixel(3, 3) == red);
    CHECK(img.pixel(4, 0) == green && img.pixel(7, 3) == green);
    CHECK(img.pixel(0, 4) == blue && img.pixel(3, 7) == blue);
    CHECK(img.pixel(4, 4) == white && img.pixel(7, 7) == white);
  }
  // Edges that are not a multiple of four still store whole blocks; the picture is cut out
  // of them.
  {
    const QImage img = blp::decode(makeBlp(kEncDxt, 0, 0, 6, 5, four));
    CHECK(img.width() == 6 && img.height() == 5);
    CHECK(img.pixel(3, 3) == red && img.pixel(5, 0) == green);
    CHECK(img.pixel(0, 4) == blue && img.pixel(5, 4) == white);
  }
  // One pixel is one block.
  {
    const QImage img = blp::decode(makeBlp(kEncDxt, 0, 0, 1, 1, solidBlock(kBlue)));
    CHECK(img.width() == 1 && img.height() == 1 && img.pixel(0, 0) == blue);
  }
}

void testPalette()
{
  // 3x3, so that the alpha bits and nibbles run across byte borders. Pixel i shows palette
  // entry i+1, colour (10k, 20k, 5k); the palette's own alpha byte is filled with junk.
  QByteArray index;
  for (int i = 0; i < 9; ++i)
    index.append(char(i + 1));
  const auto build = [&](int alphaDepth, const QByteArray& alpha) {
    QByteArray b = makeBlp(kEncPalette, alphaDepth, 0, 3, 3, index + alpha);
    for (int k = 0; k < 256; ++k)
      setPalette(b, k, (k * 10) & 255, (k * 20) & 255, (k * 5) & 255, 99);
    return b;
  };
  const auto pixelsAre = [&](const QImage& img, const int alpha[9]) {
    if (img.width() != 3 || img.height() != 3)
      return false;
    for (int i = 0; i < 9; ++i) {
      const int k = i + 1;
      if (img.pixel(i % 3, i / 3) != qRgba(k * 10, k * 20, k * 5, alpha[i]))
        return false;
    }
    return true;
  };

  {
    const int solid[9] = {255, 255, 255, 255, 255, 255, 255, 255, 255};
    CHECK(pixelsAre(blp::decode(build(0, QByteArray())), solid));
  }
  {
    // One bit a pixel, the first pixel in the lowest bit: 1010 0101, then pixel 8.
    const int expect[9] = {255, 0, 255, 0, 0, 255, 0, 255, 255};
    CHECK(pixelsAre(blp::decode(build(1, bytes({0xA5, 0x01}))), expect));
  }
  {
    // Four bits a pixel, low nibble first: 0 3 6 9 12 15 2 5 8.
    const int expect[9] = {0, 51, 102, 153, 204, 255, 34, 85, 136};
    CHECK(pixelsAre(blp::decode(build(4, bytes({0x30, 0x96, 0xFC, 0x52, 0x08}))), expect));
  }
  {
    const int expect[9] = {0, 30, 60, 90, 120, 150, 180, 210, 240};
    CHECK(pixelsAre(blp::decode(build(8, bytes({0, 30, 60, 90, 120, 150, 180, 210, 240}))), expect));
  }
  // An alpha depth the format does not have.
  QString err;
  CHECK(blp::decode(build(2, bytes({0, 0, 0, 0, 0, 0, 0, 0, 0})), &err).isNull());
  CHECK(!err.isEmpty());
}

void testBgra()
{
  // Blue, green, red, alpha -- two pixels a row.
  const QByteArray px = bytes({1, 2, 3, 4,   10, 20, 30, 40,
                               50, 60, 70, 80,   255, 254, 253, 0});
  for (int encoding = 3; encoding <= 4; ++encoding) {
    const QImage img = blp::decode(makeBlp(encoding, 8, 0, 2, 2, px));
    CHECK(img.width() == 2 && img.height() == 2);
    CHECK(img.pixel(0, 0) == qRgba(3, 2, 1, 4));
    CHECK(img.pixel(1, 0) == qRgba(30, 20, 10, 40));
    CHECK(img.pixel(0, 1) == qRgba(70, 60, 50, 80));
    CHECK(img.pixel(1, 1) == qRgba(253, 254, 255, 0));
  }
  // No alpha declared: the fourth byte is padding.
  const QImage img = blp::decode(makeBlp(kEncBgra, 0, 0, 2, 2, px));
  CHECK(img.pixel(0, 0) == qRgba(3, 2, 1, 255));
  CHECK(img.pixel(1, 1) == qRgba(253, 254, 255, 255));
}

void testFirstMipIsUsed()
{
  // The smaller level is put FIRST in the file, and only the table says which is which. A
  // decoder that reads "whatever follows the header" shows green.
  QByteArray b = makeBlp(kEncDxt, 0, 0, 4, 4, solidBlock(kGreen) + solidBlock(kRed));
  b[11] = char(1);
  put32(b, kMipOffsets, uint32_t(kHeaderBytes + 8));
  put32(b, kMipSizes, 8);
  put32(b, kMipOffsets + 4, uint32_t(kHeaderBytes));
  put32(b, kMipSizes + 4, 8);
  const QImage img = blp::decode(b);
  CHECK(img.width() == 4 && img.height() == 4);
  CHECK(img.pixel(0, 0) == qRgba(255, 0, 0, 255));
  CHECK(img.pixel(3, 3) == qRgba(255, 0, 0, 255));
}

// --- the decoder: files that lie ----------------------------------------------------------------

bool refused(const QByteArray& file)
{
  QString err = QStringLiteral("stale");
  const QImage img = blp::decode(file, &err);
  // Refused means: no picture, and a reason that was written by this call.
  return img.isNull() && !err.isEmpty() && err != QStringLiteral("stale");
}

void testRefusals()
{
  const QByteArray good = makeBlp(kEncDxt, 0, 0, 4, 4, solidBlock(kRed));
  {
    QString err = QStringLiteral("stale");
    CHECK(!blp::decode(good, &err).isNull());
    CHECK(err.isEmpty());                      // a success leaves no old message behind
    CHECK(!blp::decode(good).isNull());        // and the reason is optional
  }

  CHECK(refused(QByteArray()));
  CHECK(refused(QByteArray("BLP2")));
  CHECK(refused(good.left(kHeaderBytes - 1)));
  CHECK(refused(good.left(kHeaderBytes)));     // a whole header and not one pixel
  CHECK(refused(good.left(good.size() - 1)));  // one byte short

  // Not this format, or a part of it that is not read.
  { QByteArray b = good; b[3] = '1'; CHECK(refused(b)); }
  { QByteArray b = good; put32(b, 4, 0); CHECK(refused(b)); }           // the JPEG variant
  { QByteArray b = good; put32(b, 4, 2); CHECK(refused(b)); }           // no such type
  {
    // The reason names what was found: only type 0 is JPEG.
    QString jpeg, unknown;
    QByteArray b = good;
    put32(b, 4, 0);
    blp::decode(b, &jpeg);
    put32(b, 4, 2);
    blp::decode(b, &unknown);
    CHECK(jpeg.contains(QStringLiteral("JPEG")));
    CHECK(!unknown.contains(QStringLiteral("JPEG")) && unknown.contains(QStringLiteral("2")));
  }
  { QByteArray b = good; b[8] = 0; CHECK(refused(b)); }
  { QByteArray b = good; b[8] = 5; CHECK(refused(b)); }
  // A newer block format. Sixteen bytes, so that the file is long enough for DXT3 and DXT5 and
  // is refused for its format, not for its length.
  CHECK(refused(makeBlp(kEncDxt, 8, 11, 4, 4, QByteArray(16, '\0'))));
  CHECK(refused(makeBlp(kEncDxt, 4, 2, 4, 4, QByteArray(16, '\0'))));
  CHECK(!blp::decode(makeBlp(kEncDxt, 8, 1, 4, 4, QByteArray(16, '\0'))).isNull());

  // Sizes. 0xFFFFFFFF x 0xFFFFFFFF multiplies out to 1 in 32 bits; 0x80000004 is negative as
  // an int. Neither may get as far as an allocation.
  { QByteArray b = good; put32(b, 12, 0); CHECK(refused(b)); }
  { QByteArray b = good; put32(b, 16, 0); CHECK(refused(b)); }
  { QByteArray b = good; put32(b, 12, 513); CHECK(refused(b)); }
  { QByteArray b = good; put32(b, 16, 513); CHECK(refused(b)); }
  { QByteArray b = good; put32(b, 12, 0xFFFFFFFFu); put32(b, 16, 0xFFFFFFFFu); CHECK(refused(b)); }
  { QByteArray b = good; put32(b, 12, 0x80000004u); CHECK(refused(b)); }
  { QByteArray b = good; put32(b, 12, 0x10000u); put32(b, 16, 0x10000u); CHECK(refused(b)); }

  // A header that claims more picture than the file holds: the usual damage.
  { QByteArray b = good; put32(b, 12, 64); put32(b, 16, 64); CHECK(refused(b)); }
  { QByteArray b = good; put32(b, 12, 8); CHECK(refused(b)); }
  // ... and one that also claims the bytes are there.
  { QByteArray b = good; put32(b, 12, 64); put32(b, 16, 64); put32(b, kMipSizes, 2048); CHECK(refused(b)); }

  // Where the data is said to be.
  { QByteArray b = good; put32(b, kMipOffsets, 0); CHECK(refused(b)); }
  { QByteArray b = good; put32(b, kMipOffsets, 148); CHECK(refused(b)); }           // inside the palette
  { QByteArray b = good; put32(b, kMipOffsets, uint32_t(good.size())); CHECK(refused(b)); }
  { QByteArray b = good; put32(b, kMipOffsets, uint32_t(good.size() - 7)); CHECK(refused(b)); }
  { QByteArray b = good; put32(b, kMipOffsets, 0x7FFFFFF0u); CHECK(refused(b)); }
  { QByteArray b = good; put32(b, kMipOffsets, 0xFFFFFFF0u); CHECK(refused(b)); }
  // Offset plus size wraps to 1180 in 32 bits, which is exactly the file's length.
  { QByteArray b = good; put32(b, kMipOffsets, 0xFFFFFFF8u); put32(b, kMipSizes, 0x4A4u); CHECK(refused(b)); }
  { QByteArray b = good; put32(b, kMipSizes, 0); CHECK(refused(b)); }
  { QByteArray b = good; put32(b, kMipSizes, 7); CHECK(refused(b)); }
  { QByteArray b = good; put32(b, kMipSizes, 0xFFFFFFFFu); CHECK(refused(b)); }

  // The other encodings count their bytes differently; each one byte short.
  CHECK(refused(makeBlp(kEncBgra, 8, 0, 2, 2, QByteArray(15, '\x7f'))));
  CHECK(refused(makeBlp(kEncPalette, 0, 0, 3, 3, QByteArray(8, '\0'))));
  CHECK(refused(makeBlp(kEncPalette, 1, 0, 3, 3, QByteArray(10, '\0'))));
  CHECK(refused(makeBlp(kEncPalette, 4, 0, 3, 3, QByteArray(13, '\0'))));
  CHECK(refused(makeBlp(kEncPalette, 8, 0, 3, 3, QByteArray(17, '\0'))));
  CHECK(refused(makeBlp(kEncDxt, 8, 7, 4, 4, QByteArray(15, '\0'))));
  CHECK(!blp::decode(makeBlp(kEncPalette, 8, 0, 3, 3, QByteArray(18, '\0'))).isNull());
  CHECK(!blp::decode(makeBlp(kEncDxt, 8, 7, 4, 4, QByteArray(16, '\0'))).isNull());
}

void testLimits()
{
  // The largest picture that is accepted: 128 x 128 blocks of black.
  const QByteArray big(128 * 128 * 8, '\0');
  const QImage img = blp::decode(makeBlp(kEncDxt, 0, 0, 512, 512, big));
  CHECK(blp::kMaxEdge == 512);
  CHECK(img.width() == 512 && img.height() == 512);
  CHECK(img.pixel(511, 511) == qRgba(0, 0, 0, 255));
  CHECK(refused(makeBlp(kEncDxt, 0, 0, 516, 512, QByteArray(129 * 128 * 8, '\0'))));
  CHECK(refused(makeBlp(kEncDxt, 0, 0, 512, 516, QByteArray(129 * 128 * 8, '\0'))));
}

// Every way of cutting a file short, and every header byte turned to nonsense. Nothing to
// compare against: the point is that each of these returns -- a build with a memory checker
// turns a read past the buffer into a failure here.
void testDamage()
{
  const int idx[16] = {0, 1, 2, 3, 4, 5, 6, 7, 7, 6, 5, 4, 3, 2, 1, 0};
  QByteArray mip;
  for (int i = 0; i < 4; ++i)
    mip += alphaBlock5(240, 16, idx) + colourBlock(kRed, kBlue, kPattern);
  const QByteArray files[3] = {
    makeBlp(kEncDxt, 8, 7, 8, 8, mip),
    makeBlp(kEncPalette, 8, 0, 4, 4, QByteArray(32, '\x05')),
    makeBlp(kEncBgra, 8, 0, 4, 4, QByteArray(64, '\x40'))
  };
  for (const QByteArray& good : files) {
    CHECK(!blp::decode(good).isNull());

    bool allRefused = true;
    for (int len = 0; len < good.size(); ++len)
      allRefused = allRefused && blp::decode(good.left(len)).isNull();
    CHECK(allRefused);

    bool sane = true;
    const int values[5] = {0x00, 0x01, 0x7F, 0x80, 0xFF};
    for (int at = 0; at < kPaletteAt; ++at) {
      for (int v : values) {
        QByteArray b = good;
        b[at] = char(v);
        const QImage img = blp::decode(b);
        sane = sane && (img.isNull() || (img.width() <= blp::kMaxEdge && img.height() <= blp::kMaxEdge));
      }
    }
    CHECK(sane);
  }
}

// --- the cache ----------------------------------------------------------------------------------

// A 4x4 icon in one colour; the red channel carries the id, so a mix-up of icons shows.
QByteArray iconFor(int id)
{
  const QByteArray px = bytes({0x20, 0x40, id & 0xFF, 0xFF});
  QByteArray mip;
  for (int i = 0; i < 16; ++i)
    mip += px;
  return makeBlp(kEncBgra, 8, 0, 4, 4, mip);
}

QRgb colourOf(int id) { return qRgba(id & 0xFF, 0x40, 0x20, 0xFF); }

QRgb shown(const QPixmap& pm) { return pm.isNull() ? 0 : pm.toImage().convertToFormat(QImage::Format_ARGB32).pixel(1, 1); }

// Lets the event loop run until the cache has nothing left to do.
bool settle(IconCache& cache)
{
  QElapsedTimer clock;
  clock.start();
  while (cache.pending() > 0 && clock.elapsed() < 20000)
    QCoreApplication::processEvents();
  return cache.pending() == 0;
}

// The zero timer is the cache's only way to get work done -- and, left running, a way to keep a
// processor core busy for as long as the window is open. pending() cannot tell the difference.
bool ticking(const IconCache& cache)
{
  const QList<QTimer*> timers = cache.findChildren<QTimer*>();
  for (QTimer* timer : timers) {
    if (timer->isActive())
      return true;
  }
  return false;
}

struct Counting
{
  QHash<int, int> calls;
  QVector<int> order;
  int total() const { return order.size(); }
  IconCache::Loader loader()
  {
    return [this](int id) {
      calls[id]++;
      order.append(id);
      return iconFor(id);
    };
  }
};

void testCacheBasics()
{
  Counting game;
  IconCache cache(game.loader(), QString());
  QVector<int> ready;
  QObject::connect(&cache, &IconCache::ready, [&](int id) { ready.append(id); });

  CHECK(cache.pending() == 0);
  CHECK(!ticking(cache));
  CHECK(cache.pathFor(7).isEmpty());

  // Asking reads nothing: the answer is "not yet", and the work happens between events.
  CHECK(cache.pixmap(7).isNull());
  CHECK(cache.pixmap(7).isNull());
  CHECK(game.total() == 0);
  CHECK(cache.pending() > 0);
  CHECK(ticking(cache));

  CHECK(settle(cache));
  CHECK(!ticking(cache));                      // done: nothing keeps firing
  CHECK(game.calls.value(7) == 1);
  CHECK(ready == QVector<int>({7}));
  const QPixmap pm = cache.pixmap(7);
  CHECK(pm.width() == 4 && pm.height() == 4);
  CHECK(shown(pm) == colourOf(7));

  // From memory now: no second read, no second announcement.
  cache.pixmap(7);
  CHECK(cache.pending() == 0);
  CHECK(!ticking(cache));
  CHECK(settle(cache));
  CHECK(game.calls.value(7) == 1);
  CHECK(ready.size() == 1);

  // "No icon" is id 0 in the database; negative ids do not exist.
  CHECK(cache.pixmap(0).isNull());
  CHECK(cache.pixmap(-5).isNull());
  CHECK(cache.pending() == 0);
  CHECK(!ticking(cache));
  CHECK(game.total() == 1);

  CHECK(IconCache::defaultCacheDir() == QStringLiteral("userSettings/icon-cache"));
}

// A file the game does not have, and one that is not a picture: each is asked for once. The list
// repaints on every ready() and on every mouse move, and each repaint asks again -- a cache that
// passed that on would fetch the same missing file forever.
void testNoRetry()
{
  QTemporaryDir tmp;
  QHash<int, int> calls;
  IconCache cache([&](int id) {
    calls[id]++;
    if (id == 1)
      return QByteArray();
    if (id == 2)
      return QByteArray(2000, 'x');
    return iconFor(id);
  }, tmp.path());
  QVector<int> ready;
  QObject::connect(&cache, &IconCache::ready, [&](int id) { ready.append(id); });

  for (int round = 0; round < 5; ++round) {
    CHECK(cache.pixmap(1).isNull());
    CHECK(cache.pixmap(2).isNull());
    cache.pixmap(3);
    CHECK(settle(cache));
  }
  CHECK(calls.value(1) == 1);
  CHECK(calls.value(2) == 1);
  CHECK(calls.value(3) == 1);
  CHECK(ready == QVector<int>({3}));
  CHECK(!cache.pixmap(3).isNull());
  // A row whose icon failed goes on asking with every repaint. That must not wake the timer.
  CHECK(!ticking(cache));
  CHECK(cache.pixmap(1).isNull());
  CHECK(cache.pixmap(2).isNull());
  CHECK(!ticking(cache));
  CHECK(cache.pending() == 0);
  // Nothing is stored for them either: a later start may have the file.
  CHECK(!QFileInfo::exists(cache.pathFor(1)));
  CHECK(!QFileInfo::exists(cache.pathFor(2)));
  CHECK(QFileInfo::exists(cache.pathFor(3)));

  // No loader at all behaves like a game without icons.
  IconCache bare(IconCache::Loader(nullptr), QString());
  CHECK(bare.pixmap(4).isNull());
  CHECK(settle(bare));
  CHECK(bare.pixmap(4).isNull());
  CHECK(bare.pending() == 0);
  CHECK(!ticking(bare));
}

void testDiskCache()
{
  QTemporaryDir tmp;
  const QString dir = tmp.path() + QStringLiteral("/userSettings/icon-cache");

  // First start: read from the game, kept as <id>.png. The folder appears with the first icon.
  {
    Counting game;
    IconCache cache(game.loader(), dir);
    CHECK(cache.pathFor(41) == QDir(dir).filePath(QStringLiteral("41.png")));
    CHECK(!QFileInfo::exists(dir));
    cache.pixmap(41);
    CHECK(settle(cache));
    CHECK(game.calls.value(41) == 1);
    CHECK(QFileInfo::exists(dir + QStringLiteral("/41.png")));
    const QImage png(dir + QStringLiteral("/41.png"));
    CHECK(png.width() == 4 && png.height() == 4);
    CHECK(png.convertToFormat(QImage::Format_ARGB32).pixel(2, 2) == colourOf(41));
    CHECK(QDir(dir).entryList(QDir::Files).size() == 1);      // no temporary file left beside it
  }

  // Second start: the same picture without touching the game.
  {
    Counting game;
    IconCache cache(game.loader(), dir);
    QVector<int> ready;
    QObject::connect(&cache, &IconCache::ready, [&](int id) { ready.append(id); });
    CHECK(cache.pixmap(41).isNull());
    CHECK(settle(cache));
    CHECK(game.total() == 0);
    CHECK(!ticking(cache));
    CHECK(ready == QVector<int>({41}));
    CHECK(shown(cache.pixmap(41)) == colourOf(41));
  }

  // A file in the folder that is not a picture, an empty one, and one that is far too large to be
  // an icon: the game is asked, and the first two are replaced by what it gave.
  {
    QFile junk(dir + QStringLiteral("/42.png"));
    CHECK(junk.open(QIODevice::WriteOnly));
    junk.write("this is not a PNG");
    junk.close();
    QFile empty(dir + QStringLiteral("/43.png"));
    CHECK(empty.open(QIODevice::WriteOnly));
    empty.close();
    QImage poster(300, 300, QImage::Format_ARGB32);
    poster.fill(qRgba(1, 2, 3, 255));
    CHECK(poster.save(dir + QStringLiteral("/44.png"), "PNG"));
    // And the first half of a real one, as a power cut would leave it. (The PNG library says
    // "Read Error" on stderr when it meets this one; that line belongs to a passing run.)
    QFile whole(dir + QStringLiteral("/41.png"));
    CHECK(whole.open(QIODevice::ReadOnly));
    const QByteArray png = whole.readAll();
    QFile half(dir + QStringLiteral("/45.png"));
    CHECK(half.open(QIODevice::WriteOnly));
    half.write(png.left(png.size() / 2));
    half.close();

    Counting game;
    IconCache cache(game.loader(), dir);
    for (int id = 42; id <= 45; ++id)
      cache.pixmap(id);
    CHECK(settle(cache));
    for (int id = 42; id <= 45; ++id) {
      CHECK(game.calls.value(id) == 1);
      CHECK(shown(cache.pixmap(id)) == colourOf(id));
      CHECK(QImage(cache.pathFor(id)).width() == 4);
    }
    CHECK(QDir(dir).entryList(QDir::Files).size() == 5);       // 41..45 and nothing else
  }

  // A cache folder that cannot be made (its parent is a file) costs the disk copy, not the icon.
  {
    QFile block(tmp.path() + QStringLiteral("/blocked"));
    CHECK(block.open(QIODevice::WriteOnly));
    block.close();
    Counting game;
    IconCache cache(game.loader(), tmp.path() + QStringLiteral("/blocked/icon-cache"));
    cache.pixmap(46);
    cache.pixmap(47);
    CHECK(settle(cache));
    CHECK(shown(cache.pixmap(46)) == colourOf(46));
    CHECK(shown(cache.pixmap(47)) == colourOf(47));
    // And it is given up for the session: a folder that cannot be made is not tried again for
    // every icon, even once the obstacle is gone.
    CHECK(QFile::remove(tmp.path() + QStringLiteral("/blocked")));
    cache.pixmap(48);
    CHECK(settle(cache));
    CHECK(shown(cache.pixmap(48)) == colourOf(48));
    CHECK(!QFileInfo::exists(tmp.path() + QStringLiteral("/blocked")));
  }
}

// --- files in the cache folder that the cache did not write -------------------------------------

uint32_t crc32Of(const QByteArray& data)
{
  uint32_t crc = 0xFFFFFFFFu;
  for (int i = 0; i < data.size(); ++i) {
    crc ^= uint32_t(uchar(data[i]));
    for (int bit = 0; bit < 8; ++bit)
      crc = (crc >> 1) ^ ((crc & 1u) ? 0xEDB88320u : 0u);
  }
  return ~crc;
}

void putBig32(QByteArray& b, uint32_t v)
{
  b.append(char((v >> 24) & 0xFF));
  b.append(char((v >> 16) & 0xFF));
  b.append(char((v >> 8) & 0xFF));
  b.append(char(v & 0xFF));
}

// One PNG chunk: length, name, content, checksum over name and content.
QByteArray pngChunk(const char* name, const QByteArray& content, bool breakChecksum = false)
{
  const QByteArray body = QByteArray(name, 4) + content;
  QByteArray b;
  putBig32(b, uint32_t(content.size()));
  b += body;
  putBig32(b, crc32Of(body) ^ (breakChecksum ? 1u : 0u));
  return b;
}

// A grey picture of the given size, sound up to and including its pixels. Behind the pixels
// sits a text chunk with a wrong checksum, which the PNG library answers with a warning -- but
// only when it gets that far, that is, after it has unpacked every row.
QByteArray pngWithTripwire(uint32_t w, uint32_t h)
{
  QByteArray header;
  putBig32(header, w);
  putBig32(header, h);
  header += bytes({8, 0, 0, 0, 0});             // 8 bits, grey, no interlace
  QByteArray rows(int((w + 1) * h), '\x40');
  for (uint32_t y = 0; y < h; ++y)
    rows[int(y * (w + 1))] = '\0';              // each row starts with its filter type
  return bytes({0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'})
         + pngChunk("IHDR", header)
         + pngChunk("IDAT", qCompress(rows).mid(4))    // qCompress puts four bytes of its own in front
         + pngChunk("tEXt", QByteArray("Comment\0x", 9), true)
         + pngChunk("IEND", QByteArray());
}

int pngMessages = 0;

void countPngMessages(QtMsgType, const QMessageLogContext&, const QString& text)
{
  if (text.contains(QStringLiteral("libpng")))
    ++pngMessages;
}

bool writeFile(const QString& path, const QByteArray& content)
{
  QFile file(path);
  return file.open(QIODevice::WriteOnly) && file.write(content) == content.size();
}

// The cache folder is the user's: anything may lie in it under an icon's name. None of it is
// shown, each is fetched from the game and replaced -- and none of it costs more than a look at
// its size.
void testForeignCacheFiles()
{
  QTemporaryDir tmp;
  const QString dir = tmp.path();
  const QRgb wrong = qRgba(9, 9, 9, 255);
  QImage small(4, 4, QImage::Format_ARGB32);
  small.fill(wrong);

  // 51: a picture in another format. A reader that is not tied to PNG could still read it.
  // The format is named here because Qt 5.13 (the Windows build) does not fall back to the
  // content after the PNG reader chosen by the suffix fails; Qt 5.15 does.
  CHECK(small.save(dir + QStringLiteral("/51.png"), "BMP"));
  CHECK(QImage(dir + QStringLiteral("/51.png"), "BMP").pixel(1, 1) == wrong);

  // 52: a sound PNG of icon size in a file far larger than this class ever writes. The PNG
  // reader stops at the end of the picture and would not mind the rest.
  {
    QFile file(dir + QStringLiteral("/52.png"));
    CHECK(file.open(QIODevice::WriteOnly));
    CHECK(small.save(&file, "PNG"));
    file.write(QByteArray(300 * 1024, '\0'));
    file.close();
    CHECK(QImage(dir + QStringLiteral("/52.png"), "PNG").pixel(1, 1) == wrong);
  }

  // 53: one pixel wider than an icon. It has to be turned away by its header: a small file can
  // claim a picture of hundreds of megabytes, and unpacking that to measure it would freeze the
  // window. The tripwire tells whether the pixels were read.
  const QtMessageHandler before = qInstallMessageHandler(countPngMessages);
  CHECK(writeFile(dir + QStringLiteral("/53.png"), pngWithTripwire(65, 64)));
  pngMessages = 0;
  const QImage unpacked(dir + QStringLiteral("/53.png"), "PNG");
  const bool tripwireWorks = pngMessages > 0 && unpacked.width() == 65 && unpacked.height() == 64;

  // 54: exactly icon size is one of ours and is taken from the folder.
  const QRgb kept = qRgba(200, 100, 50, 255);
  QImage full(64, 64, QImage::Format_ARGB32);
  full.fill(kept);
  CHECK(full.save(dir + QStringLiteral("/54.png"), "PNG"));

  Counting game;
  IconCache cache(game.loader(), dir);
  pngMessages = 0;
  cache.pixmap(53);
  CHECK(settle(cache));
  const int whenTurnedAway = pngMessages;
  for (int id = 51; id <= 54; ++id)
    cache.pixmap(id);
  CHECK(settle(cache));
  qInstallMessageHandler(before);

  for (int id = 51; id <= 53; ++id) {
    CHECK(game.calls.value(id) == 1);
    CHECK(shown(cache.pixmap(id)) == colourOf(id));
    CHECK(QImage(cache.pathFor(id), "PNG").width() == 4);
    CHECK(QFileInfo(cache.pathFor(id)).size() < 1024);
  }
  CHECK(game.calls.value(54) == 0);
  CHECK(cache.pixmap(54).width() == 64 && cache.pixmap(54).height() == 64);
  CHECK(shown(cache.pixmap(54)) == kept);

  // A PNG library that does not warn about the chunk leaves this one check without teeth; it
  // cannot make it fail.
  if (tripwireWorks)
    CHECK(whenTurnedAway == 0);
  else
    std::printf("note: no warning from the PNG library; header-before-pixels is not checked here\n");
}

// Art larger than an icon is shrunk before it is kept: 2,000 pixmaps of 512 px would be two
// gigabytes.
void testShrink()
{
  QTemporaryDir tmp;
  IconCache cache([](int id) {
    const int w = 128, h = id == 1 ? 128 : 64;
    return makeBlp(kEncBgra, 0, 0, uint32_t(w), uint32_t(h), QByteArray(w * h * 4, '\x55'));
  }, tmp.path());
  cache.pixmap(1);
  cache.pixmap(2);
  CHECK(settle(cache));
  CHECK(IconCache::kIconEdge == 64);
  CHECK(cache.pixmap(1).width() == 64 && cache.pixmap(1).height() == 64);
  CHECK(cache.pixmap(2).width() == 64 && cache.pixmap(2).height() == 32);
  CHECK(QImage(cache.pathFor(1)).width() == 64);
}

// Newest wishes first, in the order they were asked; the oldest fall off at kMaxPending.
void testOrderAndLimit()
{
  CHECK(IconCache::kMaxPending == 256);
  QVector<int> order;
  IconCache* self = nullptr;
  IconCache cache([&](int id) {
    order.append(id);
    // While the first icon is being read the list is scrolled: ten new rows come into view.
    if (id == 1) {
      for (int k = 1000; k < 1010; ++k)
        self->pixmap(k);
    }
    return iconFor(id);
  }, QString());
  self = &cache;

  for (int id = 1; id <= 256; ++id)
    cache.pixmap(id);
  CHECK(settle(cache));

  // 1, then the ten new ones, then 2..247: the last nine of the old rows gave way.
  QVector<int> expect;
  expect.append(1);
  for (int k = 1000; k < 1010; ++k)
    expect.append(k);
  for (int id = 2; id <= 247; ++id)
    expect.append(id);
  CHECK(order.size() == 257);
  CHECK(order == expect);
  CHECK(!cache.pixmap(247).isNull());
  CHECK(cache.pending() == 0);

  // Forgotten is not failed: asked again, the row gets its icon.
  CHECK(cache.pixmap(256).isNull());
  CHECK(settle(cache));
  CHECK(!cache.pixmap(256).isNull());
  CHECK(order.size() == 258);
  CHECK(!ticking(cache));
}

void testMemoryCap()
{
  CHECK(IconCache::kMemoryCap == 2000);
  Counting game;
  IconCache cache(game.loader(), QString());
  for (int first = 1; first <= 2000; first += 200) {
    for (int id = first; id < first + 200; ++id)
      cache.pixmap(id);
    CHECK(settle(cache));
  }
  CHECK(game.total() == 2000);
  // Full, and all of it still there. Showing icon 1 makes it the most recently used.
  CHECK(!cache.pixmap(2000).isNull());
  CHECK(!cache.pixmap(1).isNull());
  CHECK(game.total() == 2000);

  // One more: the one that has gone unshown the longest makes room -- that is 2 now, not 1.
  cache.pixmap(2001);
  CHECK(settle(cache));
  CHECK(!cache.pixmap(1).isNull());
  CHECK(!cache.pixmap(2001).isNull());
  CHECK(cache.pending() == 0);
  CHECK(cache.pixmap(2).isNull());
  CHECK(settle(cache));
  CHECK(game.calls.value(2) == 2);
  CHECK(game.calls.value(1) == 1);
  CHECK(game.total() == 2002);
}

// In online mode a read is a download. The window has to get its turn between two of them, or a
// screenful of new rows freezes it for as long as all their icons take together.
void testSlices()
{
  CHECK(IconCache::kSliceMs == 4);
  int turns = 0;
  QTimer other;
  other.setInterval(0);
  QObject::connect(&other, &QTimer::timeout, [&]() { ++turns; });
  other.start();

  QVector<int> turnsAtRead;
  IconCache cache([&](int id) {
    turnsAtRead.append(turns);
    QThread::msleep(6);                       // longer than a slice
    return iconFor(id);
  }, QString());
  for (int id = 1; id <= 5; ++id)
    cache.pixmap(id);
  CHECK(settle(cache));
  other.stop();

  CHECK(turnsAtRead.size() == 5);
  // The other timer ran between the reads. Had all five been done in one go, it would have
  // stood still.
  CHECK(turnsAtRead.size() == 5 && turnsAtRead.last() - turnsAtRead.first() >= 2);
}

// A loader that waits for a download runs an event loop of its own, and the list goes on painting
// in it. That must neither start a second read inside the first nor read the same icon twice.
void testNestedEventLoop()
{
  QHash<int, int> calls;
  int depth = 0, deepest = 0;
  IconCache* self = nullptr;
  IconCache cache([&](int id) {
    calls[id]++;
    ++depth;
    if (depth > deepest)
      deepest = depth;
    self->pixmap(id);                         // the row repaints while its icon is on the way
    if (id < 100)
      self->pixmap(id + 100);                 // and another row scrolls into view
    for (int i = 0; i < 3; ++i)
      QCoreApplication::processEvents();
    // Qt's own event dispatchers do not fire a timer from inside its handler, so the inner loop
    // above cannot show what happens if one did. The slot is therefore also called the way such
    // a dispatcher would call it.
    QMetaObject::invokeMethod(self, "work", Qt::DirectConnection);
    --depth;
    return iconFor(id);
  }, QString());
  self = &cache;

  for (int id = 1; id <= 4; ++id)
    cache.pixmap(id);
  CHECK(settle(cache));
  CHECK(deepest == 1);
  // 1..4 and the four they brought in, each read exactly once.
  bool once = calls.size() == 8;
  for (auto it = calls.constBegin(); it != calls.constEnd(); ++it)
    once = once && it.value() == 1;
  CHECK(once);
  CHECK(!cache.pixmap(1).isNull() && !cache.pixmap(104).isNull());
  CHECK(!ticking(cache));
}

}  // namespace

int main(int argc, char** argv)
{
  QGuiApplication app(argc, argv);

  testDxt1();
  testDxt3();
  testDxt5();
  testBlockGrid();
  testPalette();
  testBgra();
  testFirstMipIsUsed();
  testRefusals();
  testLimits();
  testDamage();

  testCacheBasics();
  testNoRetry();
  testDiskCache();
  testForeignCacheFiles();
  testShrink();
  testOrderAndLimit();
  testMemoryCap();
  testSlices();
  testNestedEventLoop();

  std::printf("%s (%d failing check%s)\n", failures ? "FAILED" : "ok", failures, failures == 1 ? "" : "s");
  return failures;
}
