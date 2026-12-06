#include "StarWorldPainter.hpp"
#include "StarPerformanceTelemetry.hpp"
#include "StarAnimation.hpp"
#include "StarRoot.hpp"
#include "StarConfiguration.hpp"
#include "StarAssets.hpp"
#include "StarJsonExtra.hpp"
#include "StarRandom.hpp"

namespace Star {

WorldPainter::WorldPainter() {
  m_assets = Root::singleton().assets();

  m_camera.setScreenSize({800, 600});
  m_camera.setCenterWorldPosition(Vec2F());
  m_camera.setPixelRatio(Root::singleton().configuration()->get("zoomLevel").toFloat());

  m_highlightConfig = m_assets->json("/highlights.config");
  for (auto p : m_highlightConfig.get("highlightDirectives").iterateObject())
    m_highlightDirectives.set(EntityHighlightEffectTypeNames.getLeft(p.first), {p.second.getString("underlay", ""), p.second.getString("overlay", "")});

  m_entityBarOffset = jsonToVec2F(m_assets->json("/rendering.config:entityBarOffset"));
  m_entityBarSpacing = jsonToVec2F(m_assets->json("/rendering.config:entityBarSpacing"));
  m_entityBarSize = jsonToVec2F(m_assets->json("/rendering.config:entityBarSize"));
  m_entityBarIconOffset = jsonToVec2F(m_assets->json("/rendering.config:entityBarIconOffset"));
  m_preloadTextureChance = m_assets->json("/rendering.config:preloadTextureChance").toFloat();
}

void WorldPainter::renderInit(RendererPtr renderer) {
  m_assets = Root::singleton().assets();
  m_light = {};
  m_renderedWorldEpoch.reset();

  m_renderer = std::move(renderer);
  auto textureGroup = m_renderer->createTextureGroup(TextureGroupSize::Large);
  m_textPainter = make_shared<TextPainter>(m_renderer, textureGroup);
  m_tilePainter = make_shared<TilePainter>(m_renderer);
  m_drawablePainter = make_shared<DrawablePainter>(m_renderer, make_shared<AssetTextureGroup>(textureGroup));
  m_environmentPainter = make_shared<EnvironmentPainter>(m_renderer);
}

void WorldPainter::setCameraPosition(WorldGeometry const& geometry, Vec2F const& position) {
  m_camera.setWorldGeometry(geometry);
  m_camera.setCenterWorldPosition(position);
}

void WorldPainter::scheduleTiles(WorldRenderData const& renderData, uint64_t snapshotTick) {
  if (m_tilePainter)
    m_tilePainter->schedule(camera(), renderData, snapshotTick);
}

WorldCamera& WorldPainter::camera() {
  if (m_renderCamera)
    return *m_renderCamera;
  return m_camera;
}

Vec2F WorldPainter::projectEntityAnchor(EntityId entity, Vec2F position) {
  if (auto offset = m_renderEntityOffsets.ptr(entity))
    position += *offset;
  return camera().worldToScreen(position);
}

void WorldPainter::setRenderView(RenderView view) {
  m_renderView = std::move(view);
  m_renderCamera = m_camera;
  m_renderCamera->setScreenSize(m_renderer->screenSize());
  if (m_renderView.cameraCenter)
    m_renderCamera->setCenterWorldPosition(*m_renderView.cameraCenter, true);
}

void WorldPainter::clearRenderView() {
  m_renderView = {};
  m_renderCamera.reset();
  m_renderEntityOffsets.clear();
}

void WorldPainter::update(float dt) {
  m_environmentPainter->update(dt);
}

void WorldPainter::render(WorldRenderData const& renderData, Maybe<uint64_t> snapshotTick, function<bool(WorldLightRenderData&)> lightWaiter) {
  camera().setScreenSize(m_renderer->screenSize());
  camera().setTargetPixelRatio(Root::singleton().configuration()->get("zoomLevel").toFloat());

  m_assets = Root::singleton().assets();

  m_tilePainter->setup(camera(), renderData, snapshotTick);

  // Stars, Debris Fields, Sky, and Orbiters

  // Use a fixed pixel ratio for certain things.
  float pixelRatioBasis = camera().screenSize()[1] / 1080.0f;
  float starAndDebrisRatio = lerp(0.0625f, pixelRatioBasis * 2.0f, camera().pixelRatio());
  float orbiterAndPlanetRatio = lerp(0.125f, pixelRatioBasis * 3.0f, camera().pixelRatio());

  m_environmentPainter->renderStars(starAndDebrisRatio, Vec2F(camera().screenSize()), renderData.skyRenderData);
  m_environmentPainter->renderDebrisFields(starAndDebrisRatio, Vec2F(camera().screenSize()), renderData.skyRenderData);
  if (renderData.skyRenderData.type != SkyType::Atmosphereless)
    m_environmentPainter->renderBackOrbiters(orbiterAndPlanetRatio, Vec2F(camera().screenSize()), renderData.skyRenderData);
  m_environmentPainter->renderPlanetHorizon(orbiterAndPlanetRatio, Vec2F(camera().screenSize()), renderData.skyRenderData);
  m_environmentPainter->renderSky(Vec2F(camera().screenSize()), renderData.skyRenderData);
  m_environmentPainter->renderFrontOrbiters(orbiterAndPlanetRatio, Vec2F(camera().screenSize()), renderData.skyRenderData);
  if (renderData.skyRenderData.type == SkyType::Atmosphereless)
    m_environmentPainter->renderBackOrbiters(orbiterAndPlanetRatio, Vec2F(camera().screenSize()), renderData.skyRenderData);

  m_renderer->flush();

  bool worldChanged = !m_renderedWorldEpoch || *m_renderedWorldEpoch != renderData.worldEpoch;
  if (worldChanged || m_light.generation != renderData.lightingGeneration) {
    m_light = {};
    m_light.generation = renderData.lightingGeneration;
    m_renderedWorldEpoch = renderData.worldEpoch;
  }

  bool lightMapUpdated = false;
  if (lightWaiter && !renderData.isFullbright) {
    PerformanceTelemetry::Scope trace("cpu.lighting.take");
    lightMapUpdated = lightWaiter(m_light);
  }

  bool useLightMap = !renderData.isFullbright && !m_light.map.empty();
  m_renderer->setEffectParameter("lightMapEnabled", useLightMap);
  if (!useLightMap) {
    m_renderer->setEffectParameter("lightMapMultiplier", 1.0f);
  } else {
    if (lightMapUpdated) {
      m_tilePainter->adjustLighting(renderData, m_light);
      m_renderer->setTexture("lightMap", m_light.map);
    }
    m_renderer->setEffectParameter("lightMapMultiplier", m_assets->json("/rendering.config:lightMapMultiplier").toFloat());
    m_renderer->setEffectParameter("lightMapScale", Vec2F::filled(TilePixels * camera().pixelRatio()));
    m_renderer->setEffectParameter("lightMapOffset", camera().worldToScreen(Vec2F(m_light.minPosition)));
  }

  // Parallax layers

  auto cameraCenter = camera().centerWorldPosition();
  auto parallaxDelta = camera().worldGeometry().diff(cameraCenter, m_previousCameraCenter);
  if (worldChanged || parallaxDelta.magnitude() > 10)
    m_parallaxWorldPosition = cameraCenter;
  else
    m_parallaxWorldPosition += parallaxDelta;
  m_previousCameraCenter = cameraCenter;
  m_parallaxWorldPosition[1] = cameraCenter[1];

  if (!renderData.parallaxLayers.empty())
    m_environmentPainter->renderParallaxLayers(m_parallaxWorldPosition, camera(), renderData.parallaxLayers, renderData.skyRenderData);

  // Main world layers

  struct LayerDrawables {
    EntityHighlightEffect highlight;
    List<Drawable> const* drawables;
    Vec2F offset;
  };
  Map<EntityRenderLayer, List<LayerDrawables>> entityDrawables;
  for (auto const& ed : renderData.entityDrawables) {
    Vec2F offset;
    if (ed.entityId == m_renderView.localEntity)
      offset = m_renderView.localOffset;
    else if (ed.localPose && m_renderView.fraction < 1.0f)
      offset = ed.localPose->offsetToPrevious * (1.0f - m_renderView.fraction);
    if (offset != Vec2F())
      m_renderEntityOffsets.set(ed.entityId, offset);
    for (auto const& p : ed.layers)
      entityDrawables[p.first].append({ed.highlightEffect, &p.second, offset});
  }

  auto entityDrawableIterator = entityDrawables.begin();
  auto renderEntitiesUntil = [this, &entityDrawables, &entityDrawableIterator](Maybe<EntityRenderLayer> until) {
    while (true) {
      if (entityDrawableIterator == entityDrawables.end())
        break;
      if (until && entityDrawableIterator->first >= *until)
        break;
      for (auto const& edl : entityDrawableIterator->second)
        drawEntityLayer(*edl.drawables, edl.highlight, edl.offset);
      ++entityDrawableIterator;
    }

    m_renderer->flush();
  };

  renderEntitiesUntil(RenderLayerBackgroundOverlay);
  drawDrawableSet(renderData.backgroundOverlays);
  renderEntitiesUntil(RenderLayerBackgroundTile);
  m_tilePainter->renderBackground(camera());
  renderEntitiesUntil(RenderLayerPlatform);
  m_tilePainter->renderMidground(camera());
  renderEntitiesUntil(RenderLayerBackParticle);
  renderParticles(renderData, Particle::Layer::Back);
  renderEntitiesUntil(RenderLayerLiquid);
  m_tilePainter->renderLiquid(camera());
  renderEntitiesUntil(RenderLayerMiddleParticle);
  renderParticles(renderData, Particle::Layer::Middle);
  renderEntitiesUntil(RenderLayerForegroundTile);
  m_tilePainter->renderForeground(camera());
  renderEntitiesUntil(RenderLayerForegroundOverlay);
  drawDrawableSet(renderData.foregroundOverlays);
  renderEntitiesUntil(RenderLayerFrontParticle);
  renderParticles(renderData, Particle::Layer::Front);
  renderEntitiesUntil(RenderLayerOverlay);
  drawDrawableSet(renderData.nametags);
  renderBars(renderData);
  renderEntitiesUntil({});

  auto dimLevel = round(renderData.dimLevel * 255);
  if (dimLevel != 0)
    m_renderer->render(renderFlatRect(RectF::withSize({}, Vec2F(camera().screenSize())), Vec4B(renderData.dimColor, dimLevel), 0.0f));

  int64_t textureTimeout = m_assets->json("/rendering.config:textureTimeout").toInt();
  m_textPainter->cleanup(textureTimeout);
  m_drawablePainter->cleanup(textureTimeout);
  m_environmentPainter->cleanup(textureTimeout);
  m_tilePainter->cleanup();
}

void WorldPainter::renderParticles(WorldRenderData const& renderData, Particle::Layer layer) {
  const int textParticleFontSize = m_assets->json("/rendering.config:textParticleFontSize").toInt();
  const RectF particleRenderWindow = RectF::withSize(Vec2F(), Vec2F(camera().screenSize())).padded(m_assets->json("/rendering.config:particleRenderWindowPadding").toInt());

  for (Particle const& particle : renderData.particles) {
    if (layer != particle.layer)
      continue;

    Vec2F worldPosition = particle.position;
    if (m_renderView.fraction < 1.0f)
      worldPosition += renderData.geometry.diff(particle.previousRenderPosition, particle.position) * (1.0f - m_renderView.fraction);
    Vec2F position = camera().worldToScreen(worldPosition);

    if (!particleRenderWindow.contains(position))
      continue;

    Vec2F size = Vec2F::filled(particle.size * camera().pixelRatio());

    if (particle.type == Particle::Type::Ember) {
      m_renderer->immediatePrimitives().emplace_back(std::in_place_type_t<RenderQuad>(),
        RectF(position - size / 2, position + size / 2),
        particle.color.toRgba(),
        particle.fullbright ? 0.0f : 1.0f);

    } else if (particle.type == Particle::Type::Streak) {
      // Draw a rotated quad streaking in the direction the particle is coming from.
      // Sadly this looks awful.
      Vec2F dir = particle.velocity.normalized();
      Vec2F sideHalf = dir.rot90() * camera().pixelRatio() * particle.size / 2;
      float length = particle.length * camera().pixelRatio();
      Vec4B color = particle.color.toRgba();
      float lightMapMultiplier = particle.fullbright ? 0.0f : 1.0f;
      m_renderer->immediatePrimitives().emplace_back(std::in_place_type_t<RenderQuad>(),
        position - sideHalf,
        position + sideHalf,
        position - dir * length + sideHalf,
        position - dir * length - sideHalf,
        color, lightMapMultiplier);

    } else if (particle.type == Particle::Type::Textured || particle.type == Particle::Type::Animated) {
      Drawable drawable;
      if (particle.type == Particle::Type::Textured)
        drawable = Drawable::makeImage(particle.image, 1.0f / TilePixels, true, Vec2F(0, 0));
      else
        drawable = particle.animation->drawable(1.0f / TilePixels);

      if (particle.flip && particle.flippable)
        drawable.scale(Vec2F(-1, 1));
      if (drawable.isImage() && particle.type != Particle::Type::Animated)
        drawable.imagePart().addDirectivesGroup(particle.directives, true);
      drawable.fullbright = particle.fullbright;
      drawable.color = particle.color;
      drawable.rotate(particle.rotation);
      drawable.scale(particle.size);
      drawable.translate(worldPosition);
      drawDrawable(std::move(drawable));

    } else if (particle.type == Particle::Type::Text) {
      int size = min(128.0f, round((float)textParticleFontSize * camera().pixelRatio() * particle.size));
      if (size > 0) {
        m_textPainter->setFontSize(size);
        m_textPainter->setFontColor(particle.color.toRgba());
        m_textPainter->setProcessingDirectives("");
        m_textPainter->setFont("");
        m_textPainter->renderText(particle.string, {position, HorizontalAnchor::HMidAnchor, VerticalAnchor::VMidAnchor});
      }
    }
  }

  m_renderer->flush();
}

void WorldPainter::renderBars(WorldRenderData const& renderData) {
  auto offset = m_entityBarOffset;
  for (auto const& [entity, bar] : renderData.overheadBars) {
    auto position = bar.entityPosition + offset;
    if (auto entityOffset = m_renderEntityOffsets.ptr(entity))
      position += *entityOffset;
    offset += m_entityBarSpacing;
    if (bar.icon) {
      auto iconDrawPosition = position - (m_entityBarSize / 2).round() + m_entityBarIconOffset;
      drawDrawable(Drawable::makeImage(*bar.icon, 1.0f / TilePixels, true, iconDrawPosition));
    }

    if (!bar.detailOnly) {
      auto fullBar = RectF({}, {m_entityBarSize.x() * bar.percentage, m_entityBarSize.y()});
      auto emptyBar = RectF({m_entityBarSize.x() * bar.percentage, 0.0f}, m_entityBarSize);
      auto fullColor = bar.color;
      auto emptyColor = Color::Black;

      drawDrawable(Drawable::makePoly(PolyF(emptyBar), emptyColor, position));
      drawDrawable(Drawable::makePoly(PolyF(fullBar), fullColor, position));
    }
  }

  m_renderer->flush();
}

void WorldPainter::drawEntityLayer(List<Drawable> const& drawables, EntityHighlightEffect highlightEffect, Vec2F offset) {
  highlightEffect.level *= m_highlightConfig.getFloat("maxHighlightLevel", 1.0);
  if (m_highlightDirectives.contains(highlightEffect.type) && highlightEffect.level > 0) {
    // first pass, draw underlay
    auto underlayDirectives = m_highlightDirectives[highlightEffect.type].first;
    if (!underlayDirectives.empty()) {
      for (auto& d : drawables) {
        if (d.isImage()) {
          auto underlayDrawable = Drawable(d);
          underlayDrawable.fullbright = true;
          underlayDrawable.color = Color::rgbaf(1, 1, 1, highlightEffect.level * d.color.alphaF());
          underlayDrawable.imagePart().addDirectives(underlayDirectives, true);
          drawDrawable(std::move(underlayDrawable), offset);
        }
      }
    }

    // second pass, draw main drawables and overlays
    auto overlayDirectives = m_highlightDirectives[highlightEffect.type].second;
    for (auto& d : drawables) {
      drawDrawable(d, offset);
      if (!overlayDirectives.empty() && d.isImage()) {
        auto overlayDrawable = Drawable(d);
        overlayDrawable.fullbright = true;
        overlayDrawable.color = Color::rgbaf(1, 1, 1, highlightEffect.level * d.color.alphaF());
        overlayDrawable.imagePart().addDirectives(overlayDirectives, true);
        drawDrawable(std::move(overlayDrawable), offset);
      }
    }
  } else {
    for (auto const& d : drawables)
      drawDrawable(d, offset);
  }
}

void WorldPainter::drawDrawable(Drawable drawable, Vec2F offset) {
  drawable.position = camera().worldToScreen(drawable.position + offset);
  drawable.scale(camera().pixelRatio() * TilePixels, drawable.position);

  if (drawable.isLine())
    drawable.linePart().width *= camera().pixelRatio();

  // draw the drawable if it's on screen
  // if it's not on screen, there's a random chance to pre-load
  // pre-load is not done on every tick because it's expensive to look up images with long paths
  if (RectF::withSize(Vec2F(), Vec2F(camera().screenSize())).intersects(drawable.boundBox(false)))
    m_drawablePainter->drawDrawable(drawable);
  else if (drawable.isImage() && m_preloadRandom.randf() < m_preloadTextureChance)
    m_assets->tryImage(drawable.imagePart().image);
}

void WorldPainter::drawDrawableSet(List<Drawable> const& drawables) {
  for (auto const& drawable : drawables)
    drawDrawable(drawable);

  m_renderer->flush();
}

}
