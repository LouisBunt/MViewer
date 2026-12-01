#ifndef BLPIMAGE_H
#define BLPIMAGE_H

#include <QByteArray>
#include <QImage>
#include <QString>

// A BLP2 texture read on the CPU, for the icons in the item browser.
//
// The engine can already show a BLP, but only by uploading it to the graphics card
// (Texture::load) and reading it back -- that needs the live GL context, and it trusts every
// offset the file names. A list of icons needs neither: this is the small part of the format
// an icon uses, as a plain function from bytes to a picture.
//
// QtGui only, no engine header: tests/icontest feeds it hand-built files.
namespace blp {

// The longest edge decode() accepts. Icons are 64 px; the largest interface textures are 512.
// Anything beyond that is not a picture for a list row, and a header is free to claim 4 billion.
const int kMaxEdge = 512;

// The first (largest) mip level as Format_ARGB32, top row first.
//
// Understood: palette with 0/1/4/8-bit alpha, DXT1, DXT3, DXT5 and plain BGRA. Not read: the
// JPEG variant, which no retail icon uses and which would hand file bytes to another decoder.
//
// The bytes are not trusted. Every size and offset is checked against the buffer before it is
// used; anything that does not add up gives a null image and, if asked for, one line in err.
QImage decode(const QByteArray& data, QString* err = nullptr);

}

#endif
