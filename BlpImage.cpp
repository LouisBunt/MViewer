#include "BlpImage.h"

#include <cstddef>
#include <cstdint>

#include <QColor>

namespace blp {
namespace {

// The file starts with: "BLP2", type, four attribute bytes (encoding, alpha depth, alpha
// encoding, has-mips), width, height, 16 mip offsets, 16 mip sizes -- and then always a
// 256-entry palette, used or not. Pixel data cannot begin before the end of that.
const int kOffEncoding = 8;
const int kOffAlphaDepth = 9;
const int kOffAlphaEncoding = 10;
const int kOffWidth = 12;
const int kOffHeight = 16;
const int kOffMipOffsets = 20;
const int kOffMipSizes = 84;
const int kOffPalette = 148;
const int kDataStart = kOffPalette + 256 * 4;

enum Encoding { kPalette = 1, kDxt = 2, kBgra = 3, kBgraAlt = 4 };
enum Dxt { kDxt1, kDxt3, kDxt5 };

// Read byte by byte: the buffer has no alignment to rely on, and the file is little-endian
// whatever the machine is.
inline uint32_t le16(const uchar* p)
{
  return uint32_t(p[0]) | (uint32_t(p[1]) << 8);
}

inline uint32_t le32(const uchar* p)
{
  return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}

QImage fail(QString* err, const QString& why)
{
  if (err)
    *err = why;
  return QImage();
}

struct Rgb { int r, g, b; };

// 5:6:5 to 8 bits a channel, the top bits repeated below so that full stays full.
Rgb from565(uint32_t c)
{
  const int r = int((c >> 11) & 31), g = int((c >> 5) & 63), b = int(c & 31);
  Rgb out = { (r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2) };
  return out;
}

// The colour half of a block, the same eight bytes in all three formats: two end colours
// and sixteen 2-bit choices between them. Only in DXT1 does the ORDER of the end colours
// carry meaning: first <= second turns the block into three colours and "nothing here".
// DXT3 and DXT5 have their own alpha and always use four colours.
void colourBlock(const uchar* p, bool dxt1, QRgb out[16])
{
  const uint32_t c0 = le16(p), c1 = le16(p + 2);
  const Rgb a = from565(c0), b = from565(c1);
  QRgb table[4];
  table[0] = qRgba(a.r, a.g, a.b, 255);
  table[1] = qRgba(b.r, b.g, b.b, 255);
  if (!dxt1 || c0 > c1) {
    table[2] = qRgba((2 * a.r + b.r) / 3, (2 * a.g + b.g) / 3, (2 * a.b + b.b) / 3, 255);
    table[3] = qRgba((a.r + 2 * b.r) / 3, (a.g + 2 * b.g) / 3, (a.b + 2 * b.b) / 3, 255);
  } else {
    table[2] = qRgba((a.r + b.r) / 2, (a.g + b.g) / 2, (a.b + b.b) / 2, 255);
    table[3] = qRgba(0, 0, 0, 0);
  }
  uint32_t bits = le32(p + 4);
  for (int i = 0; i < 16; ++i, bits >>= 2)
    out[i] = table[bits & 3];
}

inline QRgb withAlpha(QRgb c, int alpha)
{
  return (c & 0x00FFFFFFu) | (QRgb(alpha) << 24);
}

// DXT3: sixteen 4-bit alphas, low nibble first.
void alphaBlock3(const uchar* p, QRgb px[16])
{
  for (int i = 0; i < 16; ++i) {
    const int nibble = (p[i >> 1] >> ((i & 1) * 4)) & 15;
    px[i] = withAlpha(px[i], nibble * 17);
  }
}

// DXT5: two end alphas and sixteen 3-bit choices. As with DXT1's colours the order of the
// two ends is a switch: first > second gives six steps between them, otherwise four steps
// plus the two extremes.
void alphaBlock5(const uchar* p, QRgb px[16])
{
  const int a0 = p[0], a1 = p[1];
  int table[8];
  table[0] = a0;
  table[1] = a1;
  if (a0 > a1) {
    for (int i = 2; i < 8; ++i)
      table[i] = ((8 - i) * a0 + (i - 1) * a1) / 7;
  } else {
    for (int i = 2; i < 6; ++i)
      table[i] = ((6 - i) * a0 + (i - 1) * a1) / 5;
    table[6] = 0;
    table[7] = 255;
  }
  uint64_t bits = 0;
  for (int i = 0; i < 6; ++i)
    bits |= uint64_t(p[2 + i]) << (8 * i);
  for (int i = 0; i < 16; ++i, bits >>= 3)
    px[i] = withAlpha(px[i], table[bits & 7]);
}

// The caller has checked that src holds a block for every 4x4 cell, the ragged right and
// bottom ones included.
void decodeDxt(const uchar* src, int w, int h, Dxt kind, bool opaque, QImage& img)
{
  const int blocksX = (w + 3) / 4, blocksY = (h + 3) / 4;
  const int blockBytes = kind == kDxt1 ? 8 : 16;
  for (int by = 0; by < blocksY; ++by) {
    for (int bx = 0; bx < blocksX; ++bx) {
      const uchar* block = src + size_t(by * blocksX + bx) * size_t(blockBytes);
      QRgb px[16];
      if (kind == kDxt1) {
        colourBlock(block, true, px);
      } else {
        colourBlock(block + 8, false, px);
        if (kind == kDxt3)
          alphaBlock3(block, px);
        else
          alphaBlock5(block, px);
      }
      // A width or height that is not a multiple of four still stores whole blocks.
      for (int y = 0; y < 4 && by * 4 + y < h; ++y) {
        QRgb* line = reinterpret_cast<QRgb*>(img.scanLine(by * 4 + y));
        for (int x = 0; x < 4 && bx * 4 + x < w; ++x) {
          const QRgb c = px[y * 4 + x];
          line[bx * 4 + x] = opaque ? withAlpha(c, 255) : c;
        }
      }
    }
  }
}

// One index byte a pixel, then (if the file has alpha) a second plane with 1, 4 or 8 bits a
// pixel, lowest bits first. The palette's own alpha byte is not meaningful.
void decodePalette(const uchar* src, const uchar* palette, int w, int h, int alphaDepth, QImage& img)
{
  const int count = w * h;
  const uchar* alpha = src + count;
  for (int y = 0; y < h; ++y) {
    QRgb* line = reinterpret_cast<QRgb*>(img.scanLine(y));
    for (int x = 0; x < w; ++x) {
      const int i = y * w + x;
      const uchar* entry = palette + 4 * int(src[i]);
      int a = 255;
      if (alphaDepth == 1)
        a = ((alpha[i >> 3] >> (i & 7)) & 1) ? 255 : 0;
      else if (alphaDepth == 4)
        a = ((alpha[i >> 1] >> ((i & 1) * 4)) & 15) * 17;
      else if (alphaDepth == 8)
        a = alpha[i];
      line[x] = qRgba(entry[2], entry[1], entry[0], a);
    }
  }
}

void decodeBgra(const uchar* src, int w, int h, bool opaque, QImage& img)
{
  for (int y = 0; y < h; ++y) {
    QRgb* line = reinterpret_cast<QRgb*>(img.scanLine(y));
    const uchar* p = src + size_t(y * w) * 4;
    for (int x = 0; x < w; ++x, p += 4)
      line[x] = qRgba(p[2], p[1], p[0], opaque ? 255 : p[3]);
  }
}

}  // namespace

QImage decode(const QByteArray& data, QString* err)
{
  if (err)
    err->clear();

  const uint64_t fileSize = uint64_t(data.size());
  if (fileSize < uint64_t(kDataStart))
    return fail(err, QStringLiteral("Die Datei ist zu kurz (%1 Bytes).").arg(data.size()));

  const uchar* file = reinterpret_cast<const uchar*>(data.constData());
  if (file[0] != 'B' || file[1] != 'L' || file[2] != 'P' || file[3] != '2')
    return fail(err, QStringLiteral("Keine BLP2-Datei."));
  // Type 0 is the JPEG variant; 1 is everything this reads. No other value is known.
  const uint32_t type = le32(file + 4);
  if (type == 0)
    return fail(err, QStringLiteral("JPEG-Inhalt wird nicht gelesen."));
  if (type != 1)
    return fail(err, QStringLiteral("Unbekannter Typ %1.").arg(type));

  const int encoding = file[kOffEncoding];
  const int alphaDepth = file[kOffAlphaDepth];
  const int alphaEncoding = file[kOffAlphaEncoding];

  // Compared as the unsigned numbers the file holds; only after that are they small enough
  // for an int.
  const uint32_t rawW = le32(file + kOffWidth), rawH = le32(file + kOffHeight);
  if (rawW == 0 || rawH == 0 || rawW > uint32_t(kMaxEdge) || rawH > uint32_t(kMaxEdge))
    return fail(err, QStringLiteral("Bild mit %1 x %2 Pixeln; erlaubt sind 1 bis %3 je Kante.")
                       .arg(rawW).arg(rawH).arg(kMaxEdge));
  const int w = int(rawW), h = int(rawH);

  // What mip 0 has to hold for these dimensions. At most 512 * 512 * 4, so plain arithmetic.
  const uint64_t pixels = uint64_t(rawW) * rawH;
  uint64_t needed = 0;
  Dxt dxt = kDxt1;
  switch (encoding) {
  case kPalette:
    if (alphaDepth == 0)
      needed = pixels;
    else if (alphaDepth == 1)
      needed = pixels + (pixels + 7) / 8;
    else if (alphaDepth == 4)
      needed = pixels + (pixels + 1) / 2;
    else if (alphaDepth == 8)
      needed = pixels * 2;
    else
      return fail(err, QStringLiteral("Unbekannte Alphatiefe %1.").arg(alphaDepth));
    break;
  case kDxt:
    // Alpha of at most one bit fits DXT1. Beyond that the third attribute byte names the
    // format; a value this does not know is refused, not guessed at.
    if (alphaDepth <= 1)
      dxt = kDxt1;
    else if (alphaEncoding == 7)
      dxt = kDxt5;
    else if (alphaEncoding == 0 || alphaEncoding == 1)
      dxt = kDxt3;
    else
      return fail(err, QStringLiteral("Unbekannte Alphakodierung %1.").arg(alphaEncoding));
    needed = uint64_t((rawW + 3) / 4) * ((rawH + 3) / 4) * (dxt == kDxt1 ? 8u : 16u);
    break;
  case kBgra:
  case kBgraAlt:
    needed = pixels * 4;
    break;
  default:
    return fail(err, QStringLiteral("Unbekannte Kodierung %1.").arg(encoding));
  }

  // 64-bit sums: offset + size from the file can wrap a 32-bit one and pass a naive check.
  const uint64_t offset = le32(file + kOffMipOffsets);
  const uint64_t size = le32(file + kOffMipSizes);
  if (offset < uint64_t(kDataStart) || offset > fileSize || size > fileSize - offset)
    return fail(err, QStringLiteral("Die Bilddaten liegen nicht ganz in der Datei."));
  if (size < needed)
    return fail(err, QStringLiteral("Die Bilddaten sind zu kurz: %1 Bytes statt %2.")
                       .arg(size).arg(needed));

  QImage img(w, h, QImage::Format_ARGB32);
  if (img.isNull())
    return fail(err, QStringLiteral("Das Bild konnte nicht angelegt werden."));

  const uchar* src = file + offset;
  switch (encoding) {
  case kPalette:
    decodePalette(src, file + kOffPalette, w, h, alphaDepth, img);
    break;
  case kDxt:
    decodeDxt(src, w, h, dxt, alphaDepth == 0, img);
    break;
  default:
    decodeBgra(src, w, h, alphaDepth == 0, img);
    break;
  }
  return img;
}

}  // namespace blp
