#pragma once

#include <unordered_map>
#include <unordered_set>
#include <tuple>
#include <string>
#include <vector>
#include <functional>
#include <utility>

#include <omnetpp.h>

#include "inet/common/INETDefs.h"
#include "inet/common/InitStages.h"
#include "inet/common/ModuleRefByPar.h"
#include "inet/common/Protocol.h"
#include "inet/common/ProtocolTag_m.h"
#include "inet/common/Simsignals.h"
#include "inet/common/packet/Packet.h"

#include "inet/linklayer/common/InterfaceTag_m.h"
#include "inet/linklayer/common/MacAddress.h"
#include "inet/linklayer/common/MacAddressTag_m.h"

#include "inet/networklayer/common/L3Address.h"
#include "inet/networklayer/common/L3AddressResolver.h"
#include "inet/networklayer/common/NetworkInterface.h"
#include "inet/networklayer/contract/IInterfaceTable.h"

#include "inet/linklayer/ieee8021as/GptpPacket_m.h"

// -------- ClockUserModuleBase: INET 不同版本路径兼容 --------
#if __has_include("inet/common/clock/ClockUserModuleBase.h")
#  include "inet/common/clock/ClockUserModuleBase.h"
#elif __has_include("inet/clock/common/ClockUserModuleBase.h")
#  include "inet/clock/common/ClockUserModuleBase.h"
#elif __has_include("inet/clock/base/ClockUserModuleBase.h")
#  include "inet/clock/base/ClockUserModuleBase.h"
#else
#  error "Cannot find ClockUserModuleBase.h in your INET (checked inet/common/clock, inet/clock/common, inet/clock/base)."
#endif

#if __has_include("inet/common/clock/ClockEvent_m.h")
#  include "inet/common/clock/ClockEvent_m.h"
#elif __has_include("inet/clock/common/ClockEvent_m.h")
#  include "inet/clock/common/ClockEvent_m.h"
#else
#  error "Cannot find ClockEvent_m.h in your INET."
#endif

// -------- UDP Socket: INET 不同版本路径/命名兼容 --------
#if __has_include("inet/transportlayer/contract/udp/UdpSocket.h")
#  include "inet/transportlayer/contract/udp/UdpSocket.h"
   using GptpUdpSocket = inet::UdpSocket;
#elif __has_include("inet/transportlayer/contract/udp/UDPSocket.h")
#  include "inet/transportlayer/contract/udp/UDPSocket.h"
   using GptpUdpSocket = inet::UDPSocket;
#elif __has_include("inet/transportlayer/udp/UdpSocket.h")
#  include "inet/transportlayer/udp/UdpSocket.h"
   using GptpUdpSocket = inet::UdpSocket;
#elif __has_include("inet/transportlayer/udp/UDPSocket.h")
#  include "inet/transportlayer/udp/UDPSocket.h"
   using GptpUdpSocket = inet::UDPSocket;
#else
#  error "Cannot find UdpSocket/UDPSocket header in your INET."
#endif

// Binder（相对路径，避免 include path 没加导致找不到）
#include "../common/binder/BinderTSN5G.h"

using namespace omnetpp;

class Gptp5g : public inet::ClockUserModuleBase, public cListener
{
  public:
    enum TranslatorType {
        DS_TT = 0,
        NS_TT = 1
    };

  protected:
    // self message kinds
    static constexpr int GPTP_SELF_REQ_ANSWER_KIND   = 1001;
    static constexpr int GPTP_SELF_MSG_PDELAY_REQ    = 1002;
    static constexpr int GPTP_BIND_SOCKET_KIND       = 106;

  protected:
    // Signals
    static simsignal_t localTimeSignal;
    static simsignal_t timeDifferenceSignal;
    static simsignal_t rateRatioSignal;
    static simsignal_t peerDelaySignal;

    // Multicast for gPTP
    static const inet::MacAddress GPTP_MULTICAST_ADDRESS;

    // Parameters
    TranslatorType translatorType = DS_TT;

    inet::clocktime_t pDelayReqProcessingTime = inet::CLOCKTIME_ZERO;
    inet::clocktime_t pdelayInterval = inet::CLOCKTIME_ZERO;
    inet::clocktime_t syncInterval = inet::CLOCKTIME_ZERO;

    int localPort = -1;
    int destPort = -1;

    inet::clocktime_t correctionField = inet::CLOCKTIME_ZERO;

    // Interface table
    inet::ModuleRefByPar<inet::IInterfaceTable> interfaceTable;

    // Ports
    int fiveGPortId = -1;
    int slavePortId = -1;
    std::unordered_set<int> masterPortIds;
    std::unordered_set<int> TSNPortIds;

    // Domains
    std::unordered_set<int> domainNumbers;

    // IDs
    uint64_t clockIdentity = 0;
    uint16_t sequenceId = 1;

    // Pdelay bookkeeping
    uint16_t lastSentPdelayReqSequenceId = 0;
    bool rcvdPdelayResp = false;

    inet::clocktime_t pdelayReqEventEgressTimestamp = inet::CLOCKTIME_ZERO;
    inet::clocktime_t pdelayRespEventIngressTimestamp = inet::CLOCKTIME_ZERO;

    inet::clocktime_t peerRequestReceiptTimestamp = inet::CLOCKTIME_ZERO;
    inet::clocktime_t peerResponseOriginTimestamp = inet::CLOCKTIME_ZERO;

    inet::clocktime_t oldPdelayRespEventIngressTimestamp = inet::CLOCKTIME_ZERO;
    inet::clocktime_t oldPeerResponseOriginTimestamp = -1; // 用 -1 表示未初始化

    // Output
    double gmRateRatio = 1.0;
    inet::clocktime_t peerDelay = inet::CLOCKTIME_ZERO;
    inet::clocktime_t receivedTimeSync = inet::CLOCKTIME_ZERO;

    // Self messages
    inet::ClockEvent *selfMsgBindSocket = nullptr;
    inet::ClockEvent *selfMsgSync = nullptr;
    inet::ClockEvent *requestMsg = nullptr;
    inet::ClockEvent *selfMsgDelayReq = nullptr;

    // UDP socket
    GptpUdpSocket socket;

    // Binder
    BinderTSN5G *binder_ = nullptr;

    // ------- Residence time bookkeeping -------
    struct PairKeyHash {
        size_t operator()(const std::pair<int, uint16_t>& p) const noexcept {
            size_t h1 = std::hash<int>{}(p.first);
            size_t h2 = std::hash<uint16_t>{}(p.second);
            return h1 ^ (h2 + 0x9e3779b97f4a7c15ULL + (h1<<6) + (h1>>2));
        }
    };

    // (domain, seq) -> ingress time
    std::unordered_map<std::pair<int, uint16_t>, inet::clocktime_t, PairKeyHash> syncIngressTime;

    // (domain, seq, outPortId) -> egress time
    struct TupleHash {
        size_t operator()(const std::tuple<int, uint16_t, int>& t) const noexcept {
            size_t h1 = std::hash<int>{}(std::get<0>(t));
            size_t h2 = std::hash<uint16_t>{}(std::get<1>(t));
            size_t h3 = std::hash<int>{}(std::get<2>(t));
            return h1 ^ (h2 << 1) ^ (h3 << 2);
        }
    };
    std::unordered_map<std::tuple<int, uint16_t, int>, inet::clocktime_t, TupleHash> syncEgressTime;

  protected:
    virtual void initialize(int stage) override;
    virtual void handleMessage(cMessage *msg) override;
    virtual void receiveSignal(cComponent *source, simsignal_t simSignal, cObject *obj, cObject *details) override;

    void handleSelfMessage(cMessage *msg);

    // bookkeeping
    void recordSyncIngress(int domain, uint16_t seq, inet::clocktime_t t);
    void recordSyncEgress(int domain, uint16_t seq, int outPortId, inet::clocktime_t t);
    inet::clocktime_t computeResidence(int domain, uint16_t seq, int outPortId);
    void cleanupSyncRecord(int domain, uint16_t seq);

    // pdelay
    void sendPdelayReq();
    void sendPdelayResp(inet::GptpReqAnswerEvent *req);
    void sendPdelayRespFollowUp(int portId, const inet::GptpPdelayResp *resp);

    // send helpers
    void sendPacketToNIC(inet::Packet *packet, int portId);
    void sendPacketFromDSTT(inet::Packet *packet, int portId);
    void sendPacketFromNSTT(inet::Packet *packet, int domainNumber);

    // forwarding
    void forwardSync(inet::Packet *packet, const inet::GptpSync *gptp);
    void forwardFollowUp(inet::Packet *packet, const inet::GptpFollowUp *gptp);
    void forwardPdelayReq(inet::Packet *packet, const inet::GptpPdelayReq *gptp);
    void forwardPdelayResp(inet::Packet *packet, const inet::GptpPdelayResp *gptp);
    void forwardPdelayRespFollowUp(inet::Packet *packet, const inet::GptpPdelayRespFollowUp *gptp);

    // timestamp hooks
    const inet::GptpBase *extractGptpHeader(inet::Packet *packet);
    void handleDelayOrSendFollowUp(const inet::GptpBase *gptp, cComponent *source);

    void cancelAndDeleteMsg(cMessage *&m) {
        if (m) { cancelEvent(m); delete m; m = nullptr; }
    }

  public:
    virtual ~Gptp5g();
};

