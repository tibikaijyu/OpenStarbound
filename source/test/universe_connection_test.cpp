#include "StarUniverseConnection.hpp"
#include "StarTcp.hpp"

#include "gtest/gtest.h"

using namespace Star;

unsigned const PacketCount = 20;
uint16_t const ServerPort = 55555;

unsigned const NumLocalASyncConnections = 5;
unsigned const NumRemoteASyncConnections = 5;
unsigned const ASyncSleepMillis = 5;

unsigned const NumLocalSyncConnections = 5;
unsigned const NumRemoteSyncConnections = 5;
unsigned const SyncWaitMillis = 10000;

class ASyncClientThread : public Thread {
public:
  ASyncClientThread(UniverseConnection conn)
    : Thread("UniverseConnectionTestClientThread"), m_connection(std::move(conn)) {
    start();
  }

  virtual void run() {
    try {
      unsigned read = 0;
      unsigned written = 0;
      while (read < PacketCount || written < PacketCount) {
        m_connection.receive();
        if (read < PacketCount) {
          if (auto packet = m_connection.pullSingle()) {
            EXPECT_TRUE(convert<ProtocolRequestPacket>(packet)->requestProtocolVersion == read);
            ++read;
          }
        }

        if (written < PacketCount) {
          m_connection.push({make_shared<ProtocolRequestPacket>(written)});
          ++written;
        }
        m_connection.send();

        Thread::sleep(ASyncSleepMillis);

        if (!m_connection.isOpen())
          break;
      }

      EXPECT_EQ(PacketCount, read);
      EXPECT_EQ(PacketCount, written);
      m_connection.close();
      EXPECT_TRUE(m_connection.pull().empty());
    } catch (std::exception const& e) {
      ADD_FAILURE() << "Exception: " << outputException(e, true);
    } catch (...) {
      ADD_FAILURE();
    }
  }

private:
  UniverseConnection m_connection;
};

class SyncClientThread : public Thread {
public:
  SyncClientThread(UniverseConnection conn)
    : Thread("UniverseConnectionTestClientThread"), m_connection(std::move(conn)) {
    start();
  }

  virtual void run() {
    try {
      for (unsigned i = 0; i < PacketCount; ++i) {
        m_connection.pushSingle(make_shared<ProtocolRequestPacket>(i));
        EXPECT_TRUE(m_connection.sendAll(SyncWaitMillis));
        EXPECT_TRUE(m_connection.receiveAny(SyncWaitMillis));
        EXPECT_EQ(convert<ProtocolRequestPacket>(m_connection.pullSingle())->requestProtocolVersion, i);

        if (!m_connection.isOpen())
          break;
      }

      m_connection.close();
      EXPECT_TRUE(m_connection.pull().empty());
    } catch (std::exception const& e) {
      ADD_FAILURE() << "Exception: " << outputException(e, true);
    } catch (...) {
      ADD_FAILURE();
    }
  }

private:
  UniverseConnection m_connection;
};

TEST(UniverseConnections, All) {
  UniverseConnectionServer server([](UniverseConnectionServer* server, ConnectionId clientId, List<PacketPtr> packets) {
      server->sendPackets(clientId, packets);
    });

  ConnectionId clientId = ServerConnectionId;
  TcpServer tcpServer(HostAddressWithPort(HostAddress::localhost(), ServerPort));
  tcpServer.setAcceptCallback([&server, &clientId](TcpSocketPtr socket) {
      socket->setNonBlocking(true);
      auto conn = UniverseConnection(TcpPacketSocket::open(std::move(socket)));
      server.addConnection(++clientId, std::move(conn));
    });

  LinkedList<ASyncClientThread> localASyncClients;
  for (unsigned i = 0; i < NumLocalASyncConnections; ++i) {
    auto pair = LocalPacketSocket::openPair();
    server.addConnection(++clientId, UniverseConnection(std::move(pair.first)));
    localASyncClients.emplaceAppend(UniverseConnection(std::move(pair.second)));
  }

  LinkedList<SyncClientThread> localSyncClients;
  for (unsigned i = 0; i < NumLocalSyncConnections; ++i) {
    auto pair = LocalPacketSocket::openPair();
    server.addConnection(++clientId, UniverseConnection(std::move(pair.first)));
    localSyncClients.emplaceAppend(UniverseConnection(std::move(pair.second)));
  }

  LinkedList<ASyncClientThread> remoteASyncClients;
  for (unsigned i = 0; i < NumRemoteASyncConnections; ++i) {
    auto socket = TcpSocket::connectTo({HostAddress::localhost(), ServerPort});
    socket->setNonBlocking(true);
    remoteASyncClients.emplaceAppend(UniverseConnection(TcpPacketSocket::open(std::move(socket))));
  }

  LinkedList<SyncClientThread> remoteSyncClients;
  for (unsigned i = 0; i < NumRemoteSyncConnections; ++i) {
    auto socket = TcpSocket::connectTo({HostAddress::localhost(), ServerPort});
    socket->setNonBlocking(true);
    remoteSyncClients.emplaceAppend(UniverseConnection(TcpPacketSocket::open(std::move(socket))));
  }

  for (auto& c : localASyncClients)
    c.join();

  for (auto& c : remoteASyncClients)
    c.join();

  for (auto& c : localSyncClients)
    c.join();

  for (auto& c : remoteSyncClients)
    c.join();

  server.removeAllConnections();
}

TEST(UniverseConnections, BoundedLocalQueueKeepsOtherConnectionsMoving) {
  UniverseConnectionServer server([](UniverseConnectionServer* owner, ConnectionId id, List<PacketPtr> packets) {
    owner->sendPackets(id, std::move(packets));
  }, 1, true);

  auto slow = LocalPacketSocket::openPair();
  auto fast = LocalPacketSocket::openPair();
  slow.second->setBoundedPump(true);
  fast.second->setBoundedPump(true);
  UniverseConnection observer(std::move(fast.second));
  server.addConnection(1, UniverseConnection(std::move(slow.first)));
  server.addConnection(2, UniverseConnection(std::move(fast.first)));

  constexpr unsigned Burst = 1100;
  List<PacketPtr> burst;
  for (unsigned i = 0; i < Burst; ++i)
    burst.append(make_shared<ProtocolRequestPacket>(i));
  server.sendPackets(1, std::move(burst));

  observer.pushSingle(make_shared<ProtocolRequestPacket>(37));
  ASSERT_TRUE(observer.sendAll(3000));
  ASSERT_TRUE(observer.receiveAny(3000));
  EXPECT_EQ(convert<ProtocolRequestPacket>(observer.pullSingle())->requestProtocolVersion, 37u);

  unsigned count = 0;
  auto deadline = Timer::withMilliseconds(3000);
  while (count < Burst && !deadline.timeUp()) {
    auto packets = slow.second->receivePackets();
    EXPECT_LE(packets.size(), 128u);
    for (auto const& packet : packets)
      EXPECT_EQ(convert<ProtocolRequestPacket>(packet)->requestProtocolVersion, count++);
    if (packets.empty())
      Thread::sleep(1);
  }
  EXPECT_EQ(count, Burst);
}

namespace {
class OrderedP2PFixture : public P2PSocket {
public:
  bool isOpen() override { return true; }
  bool sendMessage(ByteArray const& bytes) override {
    messages.append(bytes);
    return true;
  }

  Maybe<ByteArray> receiveMessage() override {
    if (messages.empty())
      return {};
    return messages.takeFirst();
  }

private:
  Deque<ByteArray> messages;
};
}

TEST(UniverseConnections, BoundedP2PResumesAtTheNextPacket) {
  for (bool streamCompression : {false, true}) {
    auto socket = P2PPacketSocket::open(make_unique<OrderedP2PFixture>());
    socket->setBoundedPump(true);
    socket->setCompressionStreamEnabled(streamCompression);

    constexpr unsigned Burst = 425;
    List<PacketPtr> burst;
    for (unsigned i = 0; i < Burst; ++i)
      burst.append(make_shared<ProtocolRequestPacket>(i));
    auto payload = ByteArray(384 * 1024, 'a');
    burst.append(make_shared<ClientContextUpdatePacket>(payload));
    burst.append(make_shared<ProtocolRequestPacket>(Burst));
    socket->sendPackets(std::move(burst));

    List<PacketPtr> actual;
    for (unsigned poll = 0; poll < 20 && actual.size() < Burst + 2; ++poll) {
      socket->writeData();
      socket->readData();
      auto next = socket->receivePackets();
      EXPECT_LE(next.size(), 128u);
      actual.appendAll(std::move(next));
    }
    ASSERT_EQ(actual.size(), Burst + 2);
    for (unsigned i = 0; i < Burst; ++i)
      EXPECT_EQ(convert<ProtocolRequestPacket>(actual[i])->requestProtocolVersion, i);
    EXPECT_EQ(convert<ClientContextUpdatePacket>(actual[Burst])->updateData, payload);
    EXPECT_EQ(convert<ProtocolRequestPacket>(actual[Burst + 1])->requestProtocolVersion, Burst);
  }
}

TEST(UniverseConnections, BoundedTcpExpandsALargePacketAcrossPolls) {
  for (bool streamCompression : {false, true}) {
    HostAddressWithPort address(HostAddress::localhost(), streamCompression ? ServerPort + 2 : ServerPort + 1);
    auto listener = TcpSocket::listen(address);
    auto connection = TcpSocket::connectTo(address);
    auto accepted = listener->accept();
    connection->setNonBlocking(true);
    accepted->setNonBlocking(true);
    auto sender = TcpPacketSocket::open(std::move(connection));
    auto receiver = TcpPacketSocket::open(std::move(accepted));
    sender->setCompressionStreamEnabled(streamCompression);
    receiver->setCompressionStreamEnabled(streamCompression);
    sender->setBoundedPump(true);
    receiver->setBoundedPump(true);

    ByteArray payload(720 * 1024, 'p');
    auto large = make_shared<ClientContextUpdatePacket>(payload);
    large->setCompressionMode(PacketCompressionMode::Disabled);
    sender->sendPackets({make_shared<ProtocolRequestPacket>(9), large, make_shared<ProtocolRequestPacket>(10)});
    auto deadline = Timer::withMilliseconds(4000);
    List<PacketPtr> packets;
    while (packets.size() < 3 && !deadline.timeUp()) {
      sender->writeData();
      auto received = receiver->readData();
      packets.appendAll(receiver->receivePackets());
      if (!received)
        Thread::sleep(1);
    }
    ASSERT_EQ(packets.size(), 3u);
    EXPECT_EQ(convert<ProtocolRequestPacket>(packets[0])->requestProtocolVersion, 9u);
    EXPECT_EQ(convert<ClientContextUpdatePacket>(packets[1])->updateData, payload);
    EXPECT_EQ(convert<ProtocolRequestPacket>(packets[2])->requestProtocolVersion, 10u);
  }
}
