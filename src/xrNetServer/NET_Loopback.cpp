#include "stdafx.h"
#include "NET_Client.h"
#include "NET_Server.h"

#include <arpa/inet.h>
#include <mutex>
#include <string_view>

namespace
{
// Singleplayer hosts one local session. The lock also protects peer lifetimes
// during delivery. Recursive entry lets a server reply within OnMessage.
std::recursive_mutex loopbackMutex;
IPureServer* activeServer = nullptr;
const ClientID localClientId(1);

bool isPacket(u32 size)
{
    return size >= sizeof(u16) && size < NET_PacketSizeLimit;
}
}

void ip_address::set(LPCSTR text)
{
    in_addr address{};
    if (inet_pton(AF_INET, text, &address) != 1)
        Msg("! Bad ipAddress format [%s]", text);
    m_data.data = address.s_addr;
}

xr_string ip_address::to_string() const
{
    const in_addr address{m_data.data};
    char text[INET_ADDRSTRLEN]{};
    inet_ntop(AF_INET, &address, text, sizeof(text));
    return text;
}

IPureServer::EConnect IPureServer::Connect(LPCSTR options, GameDescriptionData& description)
{
    const std::string_view session(options ? options : "");
    const auto typeStart = session.find('/');
    const auto typeEnd = typeStart == session.npos ? session.npos : session.find('/', typeStart + 1);
    if (m_bDedicated || typeStart == session.npos ||
        session.substr(typeStart + 1, typeEnd - typeStart - 1) != "single")
        return ErrConnect;

    const std::lock_guard lock(loopbackMutex);
    if (activeServer)
        return ErrConnect;

    connect_options = options;
    loopbackDescription = description;
    psNET_Port = 0;
    activeServer = this;
    psNET_direct_connect = TRUE;
    return ErrNoError;
}

BOOL IPureClient::Connect(LPCSTR options)
{
    const std::string_view address(options ? options : "");
    const auto host = address.substr(0, address.find('/'));
    const std::lock_guard lock(loopbackMutex);
    if (net_Connected == EnmConnectionCompleted)
        return FALSE;

    if ((host != "localhost" && host != "127.0.0.1") || !activeServer)
    {
        net_Connected = EnmConnectionFails;
        OnInvalidHost();
        return FALSE;
    }

    auto& server = *activeServer;
    if (server.loopbackClient)
    {
        net_Connected = EnmConnectionFails;
        OnSessionFull();
        return FALSE;
    }

    // xrServer creates its singleplayer client before Connect2Server.
    auto* peer = server.GetClientByID(localClientId);
    if (!peer)
    {
        SClientConnectData data;
        data.clientID = localClientId;
        data.process_id = GetCurrentProcessId();
        xr_strcpy(data.name, psNET_Name);
        peer = server.new_client(&data);
        if (!peer)
        {
            net_Connected = EnmConnectionFails;
            OnConnectRejected();
            return FALSE;
        }
        server.ownsLoopbackPeer = true;
    }

    peer->ID = localClientId;
    peer->flags.bLocal = TRUE;
    peer->flags.bConnected = TRUE;
    peer->m_cAddress.set("127.0.0.1");
    peer->m_dwPort = 0;
    peer->server = &server;
    server.loopbackPeer = peer;
    server.loopbackClient = this;

    m_game_description = server.loopbackDescription;
    const std::string_view session(server.connect_options.c_str());
    const auto name = session.substr(0, session.find('/'));
    net_Hosts.push_back({shared_str(xr_string(name.data(), name.size()).c_str())});

    SetClientID(localClientId);
    net_TimeDelta = 0;
    net_Time_LastUpdate = 0;
    net_Disconnected = FALSE;
    net_Syncronised = TRUE;
    net_Connected = EnmConnectionCompleted;
    return TRUE;
}

void IPureServer::DetachLoopbackClient(bool destroyPeer)
{
    if (!loopbackClient)
        return;

    auto* client = loopbackClient;
    auto* peer = loopbackPeer;
    loopbackClient = nullptr;
    loopbackPeer = nullptr;

    client->net_Disconnected = TRUE;
    client->net_Syncronised = FALSE;
    client->net_Connected = IPureClient::EnmConnectionWait;
    client->SetClientID(ClientID{});
    client->net_Hosts.clear();
    client->net_Queue.Lock();
    while (client->net_Queue.Retreive())
        client->net_Queue.Release();
    client->net_Queue.Unlock();
    client->ClearStatistic();

    if (ownsLoopbackPeer)
    {
        ownsLoopbackPeer = false;
        peer->flags.bConnected = FALSE;
        if (destroyPeer)
            client_Destroy(peer);
        else
        {
            net_players.FindAndEraseClient([peer](IClient* entry) { return entry == peer; });
            xr_delete(peer);
        }
    }
}

void IPureServer::CloseLoopback(bool destroyPeer)
{
    const std::lock_guard lock(loopbackMutex);
    if (activeServer != this)
        return;

    activeServer = nullptr;
    psNET_direct_connect = FALSE;
    DetachLoopbackClient(destroyPeer);
}

void IPureServer::Disconnect()
{
    CloseLoopback(true);
}

void IPureClient::Disconnect()
{
    const std::lock_guard lock(loopbackMutex);
    if (activeServer && activeServer->loopbackClient == this)
        activeServer->DetachLoopbackClient(true);
    net_Connected = EnmConnectionWait;
    net_Disconnected = TRUE;
    net_Syncronised = FALSE;
}

void IPureClient::Send(NET_Packet& packet, u32 flags, u32 timeout)
{
    SendTo_LL(packet.B.data, packet.B.count, flags, timeout);
}

void IPureClient::Flush_Send_Buffer()
{
}

void IPureClient::SendTo_LL(void* data, u32 size, u32, u32)
{
    const std::lock_guard lock(loopbackMutex);
    if (!activeServer || activeServer->loopbackClient != this || !isPacket(size))
        return;

    auto& server = *activeServer;
    ++loopbackStatistics.dwMessagesTransmittedNormalPriority;
    ++server.loopbackStatistics.dwMessagesReceived;
    net_Statistic.dwBytesSended += size;
    server.stats.bytes_in += size;
    server.stats.bytes_in_real += size;
    server.loopbackPeer->stats.dwBytesReceived += size;

    server.loopbackToServer.emplace_back();
    server.loopbackToServer.back().construct(data, size);
    if (server.loopbackDelivering)
        return;

    server.loopbackDelivering = true;
    while (!server.loopbackToServer.empty() && server.loopbackClient == this)
    {
        NET_Packet packet = server.loopbackToServer.front();
        server.loopbackToServer.pop_front();
        server._Recieve(packet.B.data, packet.B.count, localClientId.value());
    }
    server.loopbackToServer.clear();
    server.loopbackDelivering = false;
}

void IPureClient::_SendTo_LL(const void* data, u32 size, u32 flags, u32 timeout)
{
    SendTo_LL(const_cast<void*>(data), size, flags, timeout);
}

void IPureClient::_Recieve(const void* data, u32 size, u32)
{
    OnMessage(const_cast<void*>(data), size);
}

void IPureServer::SendTo_LL(ClientID id, void* data, u32 size, u32, u32)
{
    const std::lock_guard lock(loopbackMutex);
    if (!loopbackClient || id != loopbackPeer->ID || !isPacket(size))
        return;

    ++loopbackStatistics.dwMessagesTransmittedNormalPriority;
    ++loopbackClient->loopbackStatistics.dwMessagesReceived;
    stats.bytes_out += size;
    stats.bytes_out_real += size;
    loopbackPeer->stats.dwBytesSended += size;
    loopbackClient->net_Statistic.dwBytesReceived += size;
    loopbackClient->_Recieve(data, size, 0);
}

void IPureServer::SendTo_Buf(ClientID id, void* data, u32 size, u32 flags, u32 timeout)
{
    IPureServer::SendTo_LL(id, data, size, flags, timeout);
}

void IPureServer::Flush_Clients_Buffers()
{
}

BOOL IPureServer::HasBandwidth(IClient* client)
{
    const std::lock_guard lock(loopbackMutex);
    if (activeServer != this || !client || !client->flags.bConnected)
        return FALSE;

    UpdateClientStatistic(client);
    client->dwTime_LastUpdate = TimeGlobal(device_timer);
    return TRUE;
}

BOOL IPureClient::net_HasBandwidth()
{
    const std::lock_guard lock(loopbackMutex);
    if (net_Disconnected || psNET_ClientUpdate <= 0)
        return FALSE;

    const u32 now = TimeGlobal(device_timer);
    const u32 interval = psNET_Flags.test(NETFLAG_MINIMIZEUPDATES) ? 1000 : 1000 / psNET_ClientUpdate;
    if (now - net_Time_LastUpdate <= interval)
        return FALSE;

    net_Time_LastUpdate = now;
    UpdateStatistic();
    return TRUE;
}

void IPureClient::UpdateStatistic()
{
    const std::lock_guard lock(loopbackMutex);
    net_Statistic.Update(loopbackStatistics);
}

void IPureClient::ClearStatistic()
{
    const std::lock_guard lock(loopbackMutex);
    loopbackStatistics = {};
    net_Statistic.Clear();
}

void IPureServer::UpdateClientStatistic(IClient* client)
{
    const std::lock_guard lock(loopbackMutex);
    client->stats.Update(loopbackStatistics);
}

bool IPureClient::GetServerAddress(ip_address& address, DWORD* port)
{
    const std::lock_guard lock(loopbackMutex);
    if (net_Disconnected)
        return false;

    address.set("127.0.0.1");
    if (port)
        *port = 0;
    return true;
}

bool IPureServer::GetClientAddress(ClientID id, ip_address& address, DWORD* port)
{
    const std::lock_guard lock(loopbackMutex);
    if (!loopbackClient || loopbackPeer->ID != id)
        return false;

    return loopbackClient->GetServerAddress(address, port);
}

bool IPureServer::DisconnectClient(IClient* client, LPCSTR reason)
{
    const std::lock_guard lock(loopbackMutex);
    if (!loopbackClient || loopbackPeer != client)
        return false;

    loopbackClient->OnSessionTerminate(reason ? reason : "");
    DetachLoopbackClient(true);
    return true;
}

bool IPureServer::DisconnectAddress(const ip_address& address, LPCSTR reason)
{
    const std::lock_guard lock(loopbackMutex);
    if (!loopbackClient || !(address == loopbackPeer->m_cAddress))
        return false;

    return DisconnectClient(loopbackPeer, reason);
}

void IPureClient::net_Syncronize()
{
    net_Syncronised = !net_Disconnected;
}

BOOL IPureClient::net_IsSyncronised()
{
    return net_Syncronised;
}

void IPureClient::timeServer_Correct(u32, u32)
{
    // Both endpoints use the same local clock.
}
