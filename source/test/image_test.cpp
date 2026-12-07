#include "StarImage.hpp"
#include "StarBuffer.hpp"
#include "StarImageProcessing.hpp"

#include "gtest/gtest.h"

using namespace Star;

TEST(ImageTest, BgrConvertSwapsChannels) {
  Image bgr(1, 1, PixelFormat::BGRA32);
  bgr.setrgb(0, 0, Vec4B(10, 20, 30, 255));
  EXPECT_EQ(bgr.getrgb(0, 0), Vec4B(10, 20, 30, 255));
  EXPECT_EQ(bgr.convert(PixelFormat::RGBA32).get(0, 0), Vec4B(10, 20, 30, 255));
}

TEST(ImageTest, BgrPngRoundTrip) {
  Image bgr(1, 1, PixelFormat::BGR24);
  bgr.setrgb(0, 0, Vec3B(10, 20, 30));
  auto buffer = make_shared<Buffer>();
  bgr.writePng(buffer);
  buffer->seek(0);
  Image read = Image::readPng(buffer);
  EXPECT_EQ(read.getrgb(0, 0).vec3(), Vec3B(10, 20, 30));
}

TEST(ImageTest, FloatPngRoundTrip) {
  Image f(1, 1, PixelFormat::RGBA_F);
  f.setF(0, 0, Color::rgbaf(2.0f, 0.5f, 0.0f, 1.0f));
  auto buffer = make_shared<Buffer>();
  f.writePng(buffer);
  buffer->seek(0);
  Image read = Image::readPng(buffer);
  EXPECT_EQ(read.get(0, 0)[0], 255);
  EXPECT_NEAR(read.get(0, 0)[1], 127, 1);
}

TEST(ImageTest, BlendClipsTheFullSignedOffsetRange) {
  Image image(2, 2, PixelFormat::RGBA32);
  image.fill(Vec4B::filled(255));
  Image mask(1, 1, PixelFormat::RGBA32);
  mask.fill(Vec4B(0, 0, 0, 255));
  auto reference = [&](String const&) { return &mask; };

  for (int offset : {std::numeric_limits<int>::min(), std::numeric_limits<int>::max()}) {
    for (Vec2I displacement : {Vec2I(offset, 0), Vec2I(0, offset)}) {
      processImageOperation(BlendImageOperation{BlendImageOperation::Multiply, {"/mask.png"}, displacement}, image, reference);
      for (unsigned y = 0; y < image.height(); ++y)
        for (unsigned x = 0; x < image.width(); ++x)
          EXPECT_EQ(image.get(x, y), Vec4B::filled(255));
    }
  }

  processImageOperation(BlendImageOperation{BlendImageOperation::Multiply, {"/mask.png"}, Vec2I(-1, -1)}, image, reference);
  EXPECT_EQ(image.get(1, 1), Vec4B(0, 0, 0, 255));
  EXPECT_EQ(image.get(0, 1), Vec4B::filled(255));
  EXPECT_EQ(image.get(1, 0), Vec4B::filled(255));
}
