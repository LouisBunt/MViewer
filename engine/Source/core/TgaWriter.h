/*
 * TgaWriter.h
 *
 * Writes a 32-bit Targa file. On Windows the exporters use CxImage for this (QImage reads
 * TGA but does not write it); on Linux CxImage is not built, and an uncompressed TGA is an
 * 18-byte header in front of the pixels.
 *
 * The file is the one CxImage produced: true colour, 32 bits per pixel, 8 alpha bits, origin
 * bottom left. The buffer's first row is the top of the image, so the rows are written last
 * to first.
 */

#ifndef _TGAWRITER_H_
#define _TGAWRITER_H_

#include <QFile>
#include <QString>

namespace core
{
  // pixelsBGRA: width * height * 4 bytes, B,G,R,A per pixel, top row first.
  inline bool writeTga32(const QString & filename, const unsigned char * pixelsBGRA, int width, int height)
  {
    if (!pixelsBGRA || width <= 0 || height <= 0 || width > 0xFFFF || height > 0xFFFF)
      return false;

    QFile file(filename);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
      return false;

    unsigned char header[18] = { 0 };
    header[2] = 2;                                   // uncompressed true colour
    header[12] = (unsigned char)(width & 0xFF);
    header[13] = (unsigned char)((width >> 8) & 0xFF);
    header[14] = (unsigned char)(height & 0xFF);
    header[15] = (unsigned char)((height >> 8) & 0xFF);
    header[16] = 32;                                 // bits per pixel
    header[17] = 8;                                  // 8 alpha bits, origin bottom left
    if (file.write((const char *)header, sizeof(header)) != (qint64)sizeof(header))
      return false;

    const qint64 rowBytes = (qint64)width * 4;
    for (int y = height - 1; y >= 0; --y)
    {
      if (file.write((const char *)pixelsBGRA + (qint64)y * rowBytes, rowBytes) != rowBytes)
        return false;
    }
    return file.flush();
  }
}

#endif /* _TGAWRITER_H_ */
