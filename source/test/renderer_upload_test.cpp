#include "StarRenderer_opengl.hpp"

#include "SDL3/SDL.h"

#include <array>
#include <iostream>
#include <vector>

namespace Star {

class RendererTextureUploadTest {
public:
  static bool run() {
    auto texture = OpenGlRenderer::createGlTexture(TextureAddressing::Clamp, TextureFiltering::Nearest);
    if (!uploadAndRead(*texture, PixelFormat::RGB24, GL_RGB, {3, 2}, 19, true, true)
        || !uploadAndRead(*texture, PixelFormat::RGB24, GL_RGB, {3, 2}, 71, true, true)
        || !uploadAndRead(*texture, PixelFormat::RGBA32, GL_RGBA, {3, 2}, 143, true, true)
        || !uploadAndRead(*texture, PixelFormat::RGBA32, GL_RGBA, {2, 5}, 209, true, true)
        || !uploadAndRead(*texture, PixelFormat::RGBA32, GL_RGBA, {2, 5}, 43, false, false))
      return false;

    ImageView empty;
    OpenGlRenderer::setTextureImage(*texture, empty, true);
    if (texture->storageFormat || glGetError() != GL_NO_ERROR)
      return false;
    return uploadAndRead(*texture, PixelFormat::RGB24, GL_RGB, {3, 2}, 61, true, true)
        && uploadAndReadFloat(*texture, {0.125f, 0.25f, 0.5f, 0.75f, 1.0f, 2.0f})
        && uploadAndReadFloat(*texture, {1.0f, 2.0f, 0.5f, 0.25f, 0.75f, 0.125f})
        && checkPartialUpload(*texture);
  }

private:
  static bool uploadAndRead(OpenGlRenderer::GlLoneTexture& texture, PixelFormat format, GLenum glFormat,
      Vec2U size, uint8_t offset, bool allowReuse, bool expectReusable) {
    std::vector<uint8_t> expected(size.x() * size.y() * bytesPerPixel(format));
    for (size_t i = 0; i < expected.size(); ++i)
      expected[i] = offset + i;
    ImageView image;
    image.format = format;
    image.size = size;
    image.data = expected.data();
    OpenGlRenderer::setTextureImage(texture, image, allowReuse);
    std::vector<uint8_t> actual(expected.size());
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glGetTexImage(GL_TEXTURE_2D, 0, glFormat, GL_UNSIGNED_BYTE, actual.data());
    return glGetError() == GL_NO_ERROR && actual == expected
        && bool(texture.storageFormat) == expectReusable && texture.textureSize == size;
  }

  static bool uploadAndReadFloat(OpenGlRenderer::GlLoneTexture& texture, std::array<float, 6> const& expected) {
    ImageView image;
    image.format = PixelFormat::RGB_F;
    image.size = {2, 1};
    image.data = reinterpret_cast<uint8_t const*>(expected.data());
    OpenGlRenderer::setTextureImage(texture, image, true);
    std::array<float, 6> actual{};
    glGetTexImage(GL_TEXTURE_2D, 0, GL_RGB, GL_FLOAT, actual.data());
    return glGetError() == GL_NO_ERROR && actual == expected && texture.storageFormat == image.format;
  }

  static bool checkPartialUpload(OpenGlRenderer::GlLoneTexture& texture) {
    std::array<uint8_t, 45> expected{};
    ImageView image;
    image.format = PixelFormat::RGB24;
    image.size = {3, 5};
    image.data = expected.data();
    OpenGlRenderer::setTextureImage(texture, image, true, true);

    // Only the middle row changes. Odd-width RGB exercises tight row packing.
    expected[19] = 141;
    expected[23] = 93;
    OpenGlRenderer::setTextureImage(texture, image, true, true);
    OpenGlRenderer::setTextureImage(texture, image, true, true);
    std::array<uint8_t, 45> actual{};
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glGetTexImage(GL_TEXTURE_2D, 0, GL_RGB, GL_UNSIGNED_BYTE, actual.data());
    return glGetError() == GL_NO_ERROR && actual == expected && texture.previousUpload.size() == expected.size();
  }
};

}

int main() {
  if (!SDL_Init(SDL_INIT_VIDEO)) {
    std::cerr << SDL_GetError() << '\n';
    return 1;
  }
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_FORWARD_COMPATIBLE_FLAG);
  auto window = SDL_CreateWindow("OpenStarbound upload test", 32, 32, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
  auto context = window ? SDL_GL_CreateContext(window) : nullptr;
  bool success = false;
  if (context) {
    auto result = glewInit();
    if (result == GLEW_OK || result == GLEW_ERROR_NO_GLX_DISPLAY) {
      glGetError();
      success = Star::RendererTextureUploadTest::run();
    }
    SDL_GL_DestroyContext(context);
  } else {
    std::cerr << SDL_GetError() << '\n';
  }
  if (window)
    SDL_DestroyWindow(window);
  SDL_Quit();
  std::cout << (success ? "Texture upload pixels matched" : "Texture upload check failed") << '\n';
  return success ? 0 : 1;
}
