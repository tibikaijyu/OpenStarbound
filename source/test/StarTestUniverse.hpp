#include "StarPlayer.hpp"
#include "StarRoot.hpp"
#include "StarUniverseClient.hpp"
#include "StarUniverseServer.hpp"

namespace Star {

class TestUniverse {
public:
  TestUniverse(Vec2U clientWindowSize, Maybe<String> checkpointPath = {});
  ~TestUniverse();

  void warpPlayer(WorldId worldId);
  WorldId currentPlayerWorld() const;

  void update(unsigned times = 1);

  List<Drawable> currentClientDrawables();
  PlayerPtr mainPlayer() const;
  WorldClientPtr worldClient() const;

private:
  Vec2U m_clientWindowSize;
  String m_storagePath;
  bool m_keepStorage;
  UniverseServerPtr m_server;
  UniverseClientPtr m_client;
  PlayerPtr m_mainPlayer;
};

}
