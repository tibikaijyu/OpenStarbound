#pragma once

#include "StarWorldRenderData.hpp"
#include "StarRenderSnapshot.hpp"
#include "StarTilePainter.hpp"
#include "StarEnvironmentPainter.hpp"
#include "StarTextPainter.hpp"
#include "StarDrawablePainter.hpp"
#include "StarRenderer.hpp"
#include "StarRandom.hpp"

namespace Star {

STAR_CLASS(WorldPainter);

// Will update client rendering window internally
class WorldPainter {
public:
  WorldPainter();

  void renderInit(RendererPtr renderer);
  void scheduleTiles(WorldRenderData const& renderData, uint64_t snapshotTick);

  void setCameraPosition(WorldGeometry const& worldGeometry, Vec2F const& position);

  WorldCamera& camera();
  Vec2F projectEntityAnchor(EntityId entity, Vec2F position);
  void setRenderView(RenderView view);
  void clearRenderView();

  void update(float dt);
  void render(WorldRenderData const& renderData, Maybe<uint64_t> snapshotTick, function<bool(WorldLightRenderData&)> lightWaiter);

private:
  void renderParticles(WorldRenderData const& renderData, Particle::Layer layer);
  void renderBars(WorldRenderData const& renderData);

  void drawEntityLayer(List<Drawable> const& drawables, EntityHighlightEffect highlightEffect, Vec2F offset);

  void drawDrawable(Drawable drawable, Vec2F offset = {});
  void drawDrawableSet(List<Drawable> const& drawable);

  WorldCamera m_camera;
  Maybe<WorldCamera> m_renderCamera;
  RenderView m_renderView;
  HashMap<EntityId, Vec2F> m_renderEntityOffsets;
  WorldLightRenderData m_light;
  Maybe<uint64_t> m_renderedWorldEpoch;

  RendererPtr m_renderer;

  TextPainterPtr m_textPainter;
  DrawablePainterPtr m_drawablePainter;
  EnvironmentPainterPtr m_environmentPainter;
  TilePainterPtr m_tilePainter;

  Json m_highlightConfig;
  Map<EntityHighlightEffectType, pair<Directives, Directives>> m_highlightDirectives;

  Vec2F m_entityBarOffset;
  Vec2F m_entityBarSpacing;
  Vec2F m_entityBarSize;
  Vec2F m_entityBarIconOffset;

  // Updated every frame

  AssetsConstPtr m_assets;
  RectF m_worldScreenRect;

  Vec2F m_previousCameraCenter;
  Vec2F m_parallaxWorldPosition;

  float m_preloadTextureChance;
  RandomSource m_preloadRandom{0x6cb431b9};
};

}
