#include "StarUniverseConnection.hpp"
#include "StarPerformanceTelemetry.hpp"
#include "StarFormat.hpp"
#include "StarLogging.hpp"
#include <thread>

namespace Star {

static const int PacketSocketPollSleep = 1;
static size_t constexpr ServerSendBatchLimit = 32;
static size_t constexpr ServerSendQueueLimit = 8192;
static size_t constexpr ServerSendBatchBytes = 256 * 1024;
static size_t constexpr ServerSendQueueBytes = 64 * 1024 * 1024;
static int64_t constexpr ServerSendQueueAgeLimit = 15000;

// Payload sizes for the bulk packet types. The fixed charge covers common
// small packets and container overhead, and count limits also apply.
static size_t sendQueueCharge(Packet const& packet) {
  size_t size = 256;
  switch (packet.type()) {
    case PacketType::TileArrayUpdate: {
      auto const& array = static_cast<TileArrayUpdatePacket const&>(packet).array;
      return size + array.size(0) * array.size(1) * sizeof(NetTile);
    }
    case PacketType::EntityCreate: {
      auto const& entity = static_cast<EntityCreatePacket const&>(packet);
      return size + entity.storeData.size() + entity.firstNetState.size();
    }
    case PacketType::EntityUpdateSet: {
      for (auto const& delta : static_cast<EntityUpdateSetPacket const&>(packet).deltas)
        size += sizeof(delta) + delta.second.size();
      return size;
    }
    case PacketType::EntityDestroy:
      return size + static_cast<EntityDestroyPacket const&>(packet).finalNetState.size();
    case PacketType::ClientContextUpdate:
      return size + static_cast<ClientContextUpdatePacket const&>(packet).updateData.size();
    case PacketType::EnvironmentUpdate: {
      auto const& environment = static_cast<EnvironmentUpdatePacket const&>(packet);
      return size + environment.skyDelta.size() + environment.weatherDelta.size();
    }
    default:
      return size;
  }
}

UniverseConnection::UniverseConnection(PacketSocketUPtr packetSocket)
    : m_packetSocket(std::move(packetSocket)) {}

UniverseConnection::UniverseConnection(UniverseConnection&& rhs) {
  operator=(std::move(rhs));
}

UniverseConnection::~UniverseConnection() {
  if (m_packetSocket)
    m_packetSocket->close();
}

UniverseConnection& UniverseConnection::operator=(UniverseConnection&& rhs) {
  MutexLocker locker(m_mutex);
  m_sendQueue = take(rhs.m_sendQueue);
  m_receiveQueue = take(rhs.m_receiveQueue);
  m_packetSocket = take(rhs.m_packetSocket);
  return *this;
}

bool UniverseConnection::isOpen() const {
  MutexLocker locker(m_mutex);
  return m_packetSocket->isOpen();
}

void UniverseConnection::close() {
  MutexLocker locker(m_mutex);
  m_packetSocket->close();
}

void UniverseConnection::push(List<PacketPtr> packets) {
  PerformanceTelemetry::Scope trace("network.connection.enqueue");
  MutexLocker locker(m_mutex);
  m_sendQueue.appendAll(std::move(packets));
}

void UniverseConnection::pushSingle(PacketPtr packet) {
  MutexLocker locker(m_mutex);
  m_sendQueue.append(std::move(packet));
}

List<PacketPtr> UniverseConnection::pull() {
  PerformanceTelemetry::Scope trace("network.connection.dequeue");
  MutexLocker locker(m_mutex);
  return List<PacketPtr>::from(take(m_receiveQueue));
}

PacketPtr UniverseConnection::pullSingle() {
  MutexLocker locker(m_mutex);
  if (m_receiveQueue.empty())
    return {};
  return m_receiveQueue.takeFirst();
}

bool UniverseConnection::send() {
  MutexLocker locker(m_mutex);
  m_packetSocket->sendPackets(take(m_sendQueue));
  return m_packetSocket->writeData();
}

bool UniverseConnection::sendAll(unsigned timeout) {
  MutexLocker locker(m_mutex);

  m_packetSocket->sendPackets(take(m_sendQueue));

  auto timer = Timer::withMilliseconds(timeout);
  while (true) {
    m_packetSocket->writeData();
    if (!m_packetSocket->sentPacketsPending())
      return true;

    if (timer.timeUp() || !m_packetSocket->isOpen())
      return false;

    Thread::sleep(PacketSocketPollSleep);
  }
}

bool UniverseConnection::receive() {
  MutexLocker locker(m_mutex);
  bool received = m_packetSocket->readData();
  m_receiveQueue.appendAll(m_packetSocket->receivePackets());
  return received;
}

bool UniverseConnection::receiveAny(unsigned timeout) {
  MutexLocker locker(m_mutex);
  if (!m_receiveQueue.empty())
    return true;

  auto timer = Timer::withMilliseconds(timeout);
  while (true) {
    m_packetSocket->readData();
    m_receiveQueue.appendAll(m_packetSocket->receivePackets());
    if (!m_receiveQueue.empty())
      return true;

    if (timer.timeUp() || !m_packetSocket->isOpen())
      return false;

    Thread::sleep(PacketSocketPollSleep);
  }
}

PacketSocket& UniverseConnection::packetSocket() {
  return *m_packetSocket;
}

Maybe<PacketStats> UniverseConnection::incomingStats() const {
  MutexLocker locker(m_mutex);
  return m_packetSocket->incomingStats();
}

Maybe<PacketStats> UniverseConnection::outgoingStats() const {
  MutexLocker locker(m_mutex);
  return m_packetSocket->outgoingStats();
}

UniverseConnectionServer::UniverseConnectionServer(PacketReceiveCallback packetReceiver, size_t numWorkerThreads, bool boundedConnections)
    : m_packetReceiver(std::move(packetReceiver)), m_boundedConnections(boundedConnections), m_shutdown(false) {
  if (numWorkerThreads == 0)
    m_numWorkerThreads = m_boundedConnections ? 2 : max<size_t>(2, std::thread::hardware_concurrency() / 4);
  else
    m_numWorkerThreads = numWorkerThreads;

  Logger::info("UniverseConnectionServer: Starting {} network worker threads", m_numWorkerThreads);
  if (m_boundedConnections)
    Logger::info("UniverseConnectionServer: Bounded connection pumps enabled");

  m_workerStats.resize(m_numWorkerThreads);

  for (size_t i = 0; i < m_numWorkerThreads; ++i) {
    m_processingThreads.append(Thread::invoke(strf("UniverseConnectionServer::worker_{}", i), [this, i]() {
      RecursiveMutexLocker connectionsLocker(m_connectionsMutex);
      try {
        while (!m_shutdown) {
          connectionsLocker.lock();
          auto connections = m_connections.pairs();
          connectionsLocker.unlock();

          bool dataTransmitted = false;
          size_t handledCount = 0;
          for (auto& p : connections) {
            if (p.second->workerIndex != i)
              continue;

            handledCount++;
            MutexLocker connectionLocker(p.second->mutex);
            auto& socket = p.second->packetSocket;
            if (!socket || !socket->isOpen()) {
              p.second->open = false;
              continue;
            }

            try {
              if (m_boundedConnections) {
                // Drain prior output before encoding another batch. Enqueue and
                // connection liveness checks never wait on the codec mutex.
                if (socket->canQueueOutgoing()) {
                  auto outgoing = takeSendBatch(*p.second);
                  dataTransmitted |= !outgoing.empty();
                  socket->sendPackets(std::move(outgoing));
                } else {
                  // Check the deadline even when the socket makes no progress.
                  MutexLocker sendLocker(p.second->sendMutex);
                  if (sendQueueTimedOut(*p.second))
                    p.second->sendOverflow = true;
                }
                if (p.second->sendOverflow) {
                  Logger::warn("UniverseConnectionServer: Closing client '{}' after its send queue exceeded its budget", p.first);
                  socket->close();
                  p.second->open = false;
                  continue;
                }
              } else {
                socket->sendPackets(take(p.second->legacySendQueue));
              }
              dataTransmitted |= socket->writeData();

              dataTransmitted |= socket->readData();
              List<PacketPtr> receivePackets = socket->receivePackets();
              p.second->open = socket->isOpen();
              if (!receivePackets.empty()) {
                dataTransmitted = true;
                p.second->lastActivityTime = Time::monotonicMilliseconds();
                m_workerStats[i].packetsProcessed += receivePackets.size();
                p.second->receiveQueue.appendAll(take(receivePackets));
              }

              if (!p.second->receiveQueue.empty()) {
                List<PacketPtr> toReceive = List<PacketPtr>::from(take(p.second->receiveQueue));
                connectionLocker.unlock();

                try {
                  m_packetReceiver(this, p.first, std::move(toReceive));
                } catch (std::exception const& e) {
                  Logger::error("Exception caught handling incoming server packets, disconnecting client '{}' {}", p.first, outputException(e, true));

                  connectionLocker.lock();
                  if (socket)
                    socket->close();
                  p.second->open = false;
                }
              }
            } catch (std::exception const& e) {
              Logger::error("Exception caught receiving incoming server packets, disconnecting client '{}' {}", p.first, outputException(e, true));
              
              connectionLocker.lock();
              if (socket)
                socket->close();
              p.second->open = false;
            }
          }
          m_workerStats[i].connectionsHandled = handledCount;

          if (!dataTransmitted)
            Thread::sleep(PacketSocketPollSleep);
        }
      } catch (std::exception const& e) {
        Logger::error("Exception caught in UniverseConnectionServer::worker_{}, closing assigned connections: {}", i, e.what());
        connectionsLocker.lock();
        for (auto& p : m_connections)
          if (p.second->workerIndex == i)
            p.second->packetSocket->close();
      }
    }));
  }
}

List<PacketPtr> UniverseConnectionServer::takeSendBatch(Connection& connection) {
  MutexLocker locker(connection.sendMutex);
  List<PacketPtr> batch;
  if (sendQueueTimedOut(connection))
    connection.sendOverflow = true;
  if (connection.sendOverflow)
    return batch;
  batch.reserve(min(connection.sendQueue.size(), ServerSendBatchLimit));
  size_t bytes = 0;
  while (!connection.sendQueue.empty() && batch.size() < ServerSendBatchLimit) {
    auto charge = connection.sendQueue.first().bytes;
    if (!batch.empty() && charge > ServerSendBatchBytes - bytes)
      break;
    batch.append(connection.sendQueue.takeFirst().packet);
    connection.queuedBytes -= charge;
    bytes += charge;
    if (bytes >= ServerSendBatchBytes)
      break;
  }
  return batch;
}

void UniverseConnectionServer::enqueuePackets(Connection& connection, List<PacketPtr> packets) {
  if (packets.empty())
    return;
  // Charge immutable packets before taking the queue lock.
  List<size_t> charges;
  charges.reserve(packets.size());
  size_t bytes = 0;
  for (auto const& packet : packets) {
    auto charge = sendQueueCharge(*packet);
    charges.append(charge);
    bytes += charge;
  }
  MutexLocker locker(connection.sendMutex);
  if (!connection.open || connection.sendOverflow)
    return;
  bool singleOversized = connection.sendQueue.empty() && packets.size() == 1;
  if (connection.sendQueue.size() + packets.size() > ServerSendQueueLimit
      || (!singleOversized && bytes > ServerSendQueueBytes - min(ServerSendQueueBytes, connection.queuedBytes))) {
    connection.sendOverflow = true;
    return;
  }
  auto const now = Time::monotonicMilliseconds();
  for (size_t i = 0; i < packets.size(); ++i)
    connection.sendQueue.append({std::move(packets[i]), charges[i], now});
  connection.queuedBytes += bytes;
}

bool UniverseConnectionServer::sendQueueTimedOut(Connection const& connection) const {
  return !connection.sendQueue.empty() && Time::monotonicMilliseconds() - connection.sendQueue.first().enqueuedAt >= ServerSendQueueAgeLimit;
}

UniverseConnectionServer::~UniverseConnectionServer() {
  m_shutdown = true;
  for (auto& thread : m_processingThreads)
    thread.finish();
  removeAllConnections();
}

bool UniverseConnectionServer::hasConnection(ConnectionId clientId) const {
  RecursiveMutexLocker connectionsLocker(m_connectionsMutex);
  return m_connections.contains(clientId);
}

List<ConnectionId> UniverseConnectionServer::allConnections() const {
  RecursiveMutexLocker connectionsLocker(m_connectionsMutex);
  return m_connections.keys();
}

bool UniverseConnectionServer::connectionIsOpen(ConnectionId clientId) const {
  RecursiveMutexLocker connectionsLocker(m_connectionsMutex);
  if (auto conn = m_connections.value(clientId)) {
    connectionsLocker.unlock();
    if (m_boundedConnections)
      return conn->open;
    MutexLocker connectionLocker(conn->mutex);
    return conn->packetSocket->isOpen();
  }

  throw UniverseConnectionException::format("No such client '{}' in UniverseConnectionServer::connectionIsOpen", clientId);
}

int64_t UniverseConnectionServer::lastActivityTime(ConnectionId clientId) const {
  RecursiveMutexLocker connectionsLocker(m_connectionsMutex);
  if (auto conn = m_connections.value(clientId)) {
    connectionsLocker.unlock();
    return conn->lastActivityTime.load();
  }
  throw UniverseConnectionException::format("No such client '{}' in UniverseConnectionServer::lastRemoteActivityTime", clientId);
}

void UniverseConnectionServer::addConnection(ConnectionId clientId, UniverseConnection uc) {
  RecursiveMutexLocker connectionsLocker(m_connectionsMutex);
  if (m_connections.contains(clientId))
    throw UniverseConnectionException::format("Client '{}' already exists in UniverseConnectionServer::addConnection", clientId);

  auto connection = make_shared<Connection>();
  connection->packetSocket = std::move(uc.m_packetSocket);
  connection->packetSocket->setBoundedPump(m_boundedConnections);
  connection->open = connection->packetSocket->isOpen();
  if (m_boundedConnections)
    enqueuePackets(*connection, std::move(uc.m_sendQueue));
  else
    connection->legacySendQueue = std::move(uc.m_sendQueue);
  connection->receiveQueue = std::move(uc.m_receiveQueue);
  connection->lastActivityTime = Time::monotonicMilliseconds();
  connection->workerIndex = clientId % m_numWorkerThreads;
  m_connections.add(clientId, std::move(connection));
}

UniverseConnection UniverseConnectionServer::removeConnection(ConnectionId clientId) {
  RecursiveMutexLocker connectionsLocker(m_connectionsMutex);
  if (!m_connections.contains(clientId))
    throw UniverseConnectionException::format("Client '{}' does not exist in UniverseConnectionServer::removeConnection", clientId);

  auto conn = m_connections.take(clientId);
  connectionsLocker.unlock();
  MutexLocker connectionLocker(conn->mutex);
  MutexLocker sendLocker(conn->sendMutex);
  conn->open = false;

  UniverseConnection uc;
  uc.m_packetSocket = take(conn->packetSocket);
  uc.m_sendQueue = std::move(conn->legacySendQueue);
  while (!conn->sendQueue.empty())
    uc.m_sendQueue.append(conn->sendQueue.takeFirst().packet);
  uc.m_receiveQueue = std::move(conn->receiveQueue);
  return uc;
}

List<UniverseConnection> UniverseConnectionServer::removeAllConnections() {
  List<UniverseConnection> removedConnections;
  RecursiveMutexLocker connectionsLocker(m_connectionsMutex);
  for (auto connectionId : m_connections.keys())
    removedConnections.append(removeConnection(connectionId));
  return removedConnections;
}

void UniverseConnectionServer::sendPackets(ConnectionId clientId, List<PacketPtr> packets) {
  RecursiveMutexLocker connectionsLocker(m_connectionsMutex);
  if (auto conn = m_connections.value(clientId)) {
    connectionsLocker.unlock();
    if (m_boundedConnections) {
      enqueuePackets(*conn, std::move(packets));
      return;
    }
    MutexLocker connectionLocker(conn->mutex);
    conn->legacySendQueue.appendAll(std::move(packets));

    if (conn->packetSocket->isOpen()) {
      conn->packetSocket->sendPackets(take(conn->legacySendQueue));
      conn->packetSocket->writeData();
    }
  } else {
    throw UniverseConnectionException::format("No such client '{}' in UniverseConnectionServer::sendPackets", clientId);
  }
}

uint64_t UniverseConnectionServer::totalPacketsProcessed() const {
  uint64_t total = 0;
  for (auto const& stats : m_workerStats)
    total += stats.packetsProcessed.load();
  return total;
}

size_t UniverseConnectionServer::numWorkerThreads() const {
  return m_numWorkerThreads;
}

}// namespace Star
