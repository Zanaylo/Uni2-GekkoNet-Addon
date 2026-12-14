#include "Infra/LoopbackTransport.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace
{
	thread_local GekkoAddon::Infra::LoopbackTransport* g_adapterTransport = nullptr;

	int64_t QpcUs()
	{
		static const int64_t freq = []
		{
			LARGE_INTEGER f = {};
			QueryPerformanceFrequency(&f);
			return f.QuadPart > 0 ? f.QuadPart : 1;
		}();

		LARGE_INTEGER now = {};
		QueryPerformanceCounter(&now);
		return (now.QuadPart * 1000000LL) / freq;
	}
}

namespace GekkoAddon::Infra
{
	LoopbackTransport::LoopbackTransport()
	{
		m_adapter.send_data = &LoopbackTransport::AdapterSend;
		m_adapter.receive_data = &LoopbackTransport::AdapterReceive;
		m_adapter.free_data = &LoopbackTransport::AdapterFree;
	}

	LoopbackTransport::~LoopbackTransport()
	{
		Close();
	}

	bool LoopbackTransport::Bind(uint16_t localPort, uint16_t peerPort, const LoopbackImpairment& impairment)
	{
		Close();

		WSADATA wsa = {};
		if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0)
			return false;

		m_wsaStarted = true;
		m_socket = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
		if (m_socket == INVALID_SOCKET)
		{
			Close();
			return false;
		}

		u_long nonBlocking = 1;
		ioctlsocket(m_socket, FIONBIO, &nonBlocking);

		sockaddr_in addr = {};
		addr.sin_family = AF_INET;
		addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		addr.sin_port = htons(localPort);
		if (bind(m_socket, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0)
		{
			Close();
			return false;
		}

		m_peerPort = peerPort;
		m_impairment = impairment;
		m_inBurstLoss = false;
		return true;
	}

	void LoopbackTransport::Close()
	{
		if (g_adapterTransport == this)
			g_adapterTransport = nullptr;

		if (m_socket != INVALID_SOCKET)
		{
			closesocket(m_socket);
			m_socket = INVALID_SOCKET;
		}

		if (m_wsaStarted)
		{
			WSACleanup();
			m_wsaStarted = false;
		}

		AcquireSRWLockExclusive(&m_lock);
		m_pending.clear();
		ReleaseSRWLockExclusive(&m_lock);
	}

	bool LoopbackTransport::Initialize()
	{
		return m_socket != INVALID_SOCKET;
	}

	int64_t LoopbackTransport::NowUs() const
	{
		return QpcUs();
	}

	uint64_t LoopbackTransport::NextRng()
	{
		uint64_t x = m_rngState;
		x ^= x >> 12;
		x ^= x << 25;
		x ^= x >> 27;
		m_rngState = x;
		return x * 0x2545F4914F6CDD1Dull;
	}

	bool LoopbackTransport::ShouldDrop()
	{
		if (m_impairment.lossPct <= 0)
			return false;

		const double u = static_cast<double>(NextRng() >> 11) * (1.0 / 9007199254740992.0);
		if (m_inBurstLoss)
		{
			m_inBurstLoss = u < 0.45;
			return true;
		}

		const double rate = static_cast<double>(m_impairment.lossPct) / 100.0;
		const double enter = rate * 0.55 / (std::max)(0.05, 1.0 - rate);
		if (u < enter)
		{
			m_inBurstLoss = true;
			return true;
		}

		return false;
	}

	int64_t LoopbackTransport::SampleDelayUs()
	{
		double delayUs = static_cast<double>(m_impairment.oneWayMs) * 1000.0;
		if (m_impairment.jitterMs > 0)
		{
			const double u = (std::max)(1e-9, 1.0 - static_cast<double>(NextRng() >> 11) * (1.0 / 9007199254740992.0));
			const double expZeroMean = (-std::log(u) - 1.0) * (static_cast<double>(m_impairment.jitterMs) * 1000.0);
			delayUs = (std::max)(delayUs * 0.5, delayUs + expZeroMean);
		}
		return static_cast<int64_t>(std::llround((std::max)(500.0, delayUs)));
	}

	bool LoopbackTransport::SendTagged(ChannelTag tag, const void* data, int length)
	{
		constexpr int kHeaderBytes = 17;
		if (m_socket == INVALID_SOCKET || data == nullptr || length <= 0 ||
			length + kHeaderBytes > static_cast<int>(kMaxPacketBytes))
		{
			return false;
		}

		if (tag == ChannelTag::Gekko && ShouldDrop())
			return true;

		uint8_t frame[kMaxPacketBytes] = {};
		frame[0] = static_cast<uint8_t>(tag);
		const uint64_t sender = m_peer == kRemoteFakeId ? kLocalFakeId : kRemoteFakeId;
		const int64_t sentAtUs = NowUs();
		memcpy(frame + 1, &sender, sizeof(sender));
		memcpy(frame + 9, &sentAtUs, sizeof(sentAtUs));
		memcpy(frame + kHeaderBytes, data, static_cast<size_t>(length));

		sockaddr_in dst = {};
		dst.sin_family = AF_INET;
		dst.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		dst.sin_port = htons(m_peerPort);

		const int sent = sendto(m_socket, reinterpret_cast<const char*>(frame), length + kHeaderBytes, 0,
			reinterpret_cast<const sockaddr*>(&dst), sizeof(dst));
		return sent == length + kHeaderBytes;
	}

	void LoopbackTransport::PumpSocket()
	{
		if (m_socket == INVALID_SOCKET)
			return;

		constexpr int kHeaderBytes = 17;
		uint8_t buf[kMaxPacketBytes] = {};

		for (int i = 0; i < 64; ++i)
		{
			sockaddr_in from = {};
			int fromLen = sizeof(from);
			const int got = recvfrom(m_socket, reinterpret_cast<char*>(buf), sizeof(buf), 0,
				reinterpret_cast<sockaddr*>(&from), &fromLen);
			if (got <= kHeaderBytes)
				break;

			QueuedPacket pkt;
			pkt.tag = static_cast<ChannelTag>(buf[0]);
			int64_t sentAtUs = 0;
			memcpy(&pkt.senderId, buf + 1, sizeof(pkt.senderId));
			memcpy(&sentAtUs, buf + 9, sizeof(sentAtUs));
			pkt.deliverAtUs = sentAtUs + (pkt.tag == ChannelTag::Gekko ? SampleDelayUs() :
				static_cast<int64_t>(m_impairment.oneWayMs) * 1000LL);
			pkt.payload.assign(buf + kHeaderBytes, buf + got);

			AcquireSRWLockExclusive(&m_lock);
			m_pending.push_back(std::move(pkt));
			ReleaseSRWLockExclusive(&m_lock);
		}
	}

	bool LoopbackTransport::SendNegotiation(const Domain::WirePacket& packet)
	{
		return SendTagged(ChannelTag::Negotiation, &packet, static_cast<int>(sizeof(packet)));
	}

	bool LoopbackTransport::ReceiveNegotiation(Domain::WirePacket& outPacket, uint64_t& outSender)
	{
		PumpSocket();
		const int64_t now = NowUs();

		AcquireSRWLockExclusive(&m_lock);
		for (auto it = m_pending.begin(); it != m_pending.end(); ++it)
		{
			if (it->tag == ChannelTag::Negotiation && it->deliverAtUs <= now)
			{
				const bool ok = Domain::NegotiationProtocol::Parse(it->payload.data(),
					static_cast<int>(it->payload.size()), outPacket);
				outSender = it->senderId;
				m_pending.erase(it);
				ReleaseSRWLockExclusive(&m_lock);
				return ok;
			}
		}
		ReleaseSRWLockExclusive(&m_lock);
		return false;
	}

	bool LoopbackTransport::SendSpectator(uint64_t, const void* data, int length)
	{
		return SendTagged(ChannelTag::Spectator, data, length);
	}

	bool LoopbackTransport::ReceiveSpectator(void* buffer, uint32_t capacity, uint32_t& outSize, uint64_t& outSender)
	{
		PumpSocket();
		const int64_t now = NowUs();

		AcquireSRWLockExclusive(&m_lock);
		for (auto it = m_pending.begin(); it != m_pending.end(); ++it)
		{
			if (it->tag == ChannelTag::Spectator && it->deliverAtUs <= now)
			{
				const uint32_t sz = static_cast<uint32_t>(it->payload.size());
				const bool fits = sz <= capacity;
				if (fits)
				{
					memcpy(buffer, it->payload.data(), sz);
					outSize = sz;
					outSender = it->senderId;
				}
				m_pending.erase(it);
				ReleaseSRWLockExclusive(&m_lock);
				return fits;
			}
		}
		ReleaseSRWLockExclusive(&m_lock);
		return false;
	}

	void LoopbackTransport::DrainSessionChannels()
	{
		PumpSocket();
		AcquireSRWLockExclusive(&m_lock);
		m_pending.clear();
		ReleaseSRWLockExclusive(&m_lock);
	}

	void LoopbackTransport::SetActiveForAdapter()
	{
		g_adapterTransport = this;
	}

	LoopbackTransport* LoopbackTransport::ActiveForAdapter()
	{
		return g_adapterTransport;
	}

	GekkoNetAdapter* LoopbackTransport::Adapter()
	{
		SetActiveForAdapter();
		return Initialize() ? &m_adapter : nullptr;
	}

	void LoopbackTransport::AdapterSend(GekkoNetAddress*, const char* data, int length)
	{
		if (g_adapterTransport == nullptr)
			return;

		g_adapterTransport->SendTagged(ChannelTag::Gekko, data, length);
	}

	GekkoNetResult** LoopbackTransport::AdapterReceive(int* length)
	{
		*length = 0;
		if (g_adapterTransport == nullptr)
			return nullptr;

		LoopbackTransport& self = *g_adapterTransport;
		self.PumpSocket();
		const int64_t now = self.NowUs();

		int count = 0;
		AcquireSRWLockExclusive(&self.m_lock);
		auto it = self.m_pending.begin();
		while (it != self.m_pending.end() && count < kMaxBatchPackets)
		{
			if (it->tag == ChannelTag::Gekko && it->deliverAtUs <= now && it->payload.size() <= kMaxPacketBytes)
			{
				PacketSlot& slot = self.m_pool[count];
				slot.steamId = self.m_peer;
				memcpy(slot.payload, it->payload.data(), it->payload.size());
				slot.result.addr.data = &slot.steamId;
				slot.result.addr.size = sizeof(slot.steamId);
				slot.result.data = slot.payload;
				slot.result.data_len = static_cast<unsigned int>(it->payload.size());
				slot.result.recv_time_us = it->deliverAtUs;
				self.m_results[count++] = &slot.result;
				it = self.m_pending.erase(it);
				continue;
			}
			++it;
		}
		ReleaseSRWLockExclusive(&self.m_lock);

		*length = count;
		return self.m_results;
	}

	void LoopbackTransport::AdapterFree(void*)
	{
	}
}
