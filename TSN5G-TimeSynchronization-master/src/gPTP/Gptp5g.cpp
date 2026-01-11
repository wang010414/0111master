/*
 *  Created on: 6 de fev. de 2024
 *      Author: vboxuser
 *
 *  Patched: fix BinderTSN5G API (setTranslatorSlave/Master), std::string loops,
 *          remove registerProtocol() (not present in some INET forks),
 *          make DispatchProtocolReq optional by __has_include.
 */

#include "Gptp5g.h"

#include "inet/common/ProtocolTag_m.h"
#include "inet/common/Simsignals.h"
#include "inet/common/ModuleAccess.h"
#include "inet/common/packet/Packet.h"
#include "inet/networklayer/common/L3AddressResolver.h"
#include "inet/networklayer/common/NetworkInterface.h"

#include "inet/linklayer/ieee8021as/GptpPacket_m.h"
#include "inet/linklayer/common/InterfaceTag_m.h"
#include "inet/linklayer/common/MacAddressTag_m.h"

#include "inet/linklayer/ethernet/common/EthernetMacHeader_m.h"
#include "inet/physicallayer/wired/ethernet/EthernetPhyHeader_m.h"
#include "inet/networklayer/ipv4/Ipv4Header_m.h"
#include "inet/transportlayer/udp/UdpHeader_m.h"

// ---- Optional tag (not available in some INET forks) ----
#if __has_include("inet/common/packet/tag/DispatchProtocolReq_m.h")
#include "inet/common/packet/tag/DispatchProtocolReq_m.h"
#define HAS_DISPATCH_PROTOCOL_REQ 1
#else
#define HAS_DISPATCH_PROTOCOL_REQ 0
#endif

namespace inet {

Define_Module(Gptp5g);

simsignal_t Gptp5g::localTimeSignal       = cComponent::registerSignal("localTime");
simsignal_t Gptp5g::timeDifferenceSignal  = cComponent::registerSignal("timeDifference");
simsignal_t Gptp5g::rateRatioSignal       = cComponent::registerSignal("rateRatio");
simsignal_t Gptp5g::peerDelaySignal       = cComponent::registerSignal("peerDelay");

// 01-80-C2-00-00-0E for Sync/Follow_Up/Pdelay_*
const MacAddress Gptp5g::GPTP_MULTICAST_ADDRESS("01:80:C2:00:00:0E");

Gptp5g::~Gptp5g()
{
    if (selfMsgBindSocket) cancelAndDeleteClockEvent(selfMsgBindSocket);
    if (selfMsgSync) cancelAndDeleteClockEvent(selfMsgSync);
    if (requestMsg) cancelAndDeleteClockEvent(requestMsg);
    if (selfMsgDelayReq) cancelAndDeleteClockEvent(selfMsgDelayReq);
}

void Gptp5g::initialize(int stage)
{
    ClockUserModuleBase::initialize(stage);

    if (stage == INITSTAGE_LOCAL) {
        translatorType = static_cast<TranslatorType>(cEnum::get("TranslatorType")->resolve(par("translatorType")));

        pDelayReqProcessingTime = par("pDelayReqProcessingTime");
        pdelayInterval = par("pdelayInterval");
        syncInterval = par("syncInterval");

        localPort = par("localPort");
        destPort = par("destPort");

        std::hash<std::string> strHash;
        clockIdentity = strHash(getFullPath());

        // binder module path is "binder" in your NED
        binder_ = check_and_cast<BinderTSN5G *>(getSimulation()->getModuleByPath("binder"));
    }

    if (stage == INITSTAGE_LINK_LAYER) {
        peerDelay = CLOCKTIME_ZERO;
        receivedTimeSync = CLOCKTIME_ZERO;
        gmRateRatio = 1.0;
        correctionField = par("correctionField");

        interfaceTable.reference(this, "interfaceTableModule", true);

        const char *fiveGPort = par("fiveGPort");
        if (*fiveGPort) {
            auto nic = CHK(interfaceTable->findInterfaceByName(fiveGPort));
            fiveGPortId = nic->getInterfaceId();
        }

        const char *str = par("slavePort");
        if (*str) {
            auto nic = CHK(interfaceTable->findInterfaceByName(str));
            slavePortId = nic->getInterfaceId();
            if (slavePortId != fiveGPortId)
                TSNPortIds.insert(slavePortId);

            nic->subscribe(transmissionEndedSignal, this);
            nic->subscribe(receptionEndedSignal, this);
        }

        auto v = check_and_cast<cValueArray *>(par("masterPorts").objectValue())->asStringVector();
        for (const auto& p : v) {
            auto nic = CHK(interfaceTable->findInterfaceByName(p.c_str()));
            int portId = nic->getInterfaceId();

            if (portId != fiveGPortId)
                TSNPortIds.insert(portId);

            masterPortIds.insert(portId);

            if (portId != slavePortId) {
                nic->subscribe(transmissionEndedSignal, this);
                nic->subscribe(receptionEndedSignal, this);
            }
        }

        // multicast membership
        if (slavePortId != -1) {
            auto ni = interfaceTable->getInterfaceById(slavePortId);
            if (!ni->matchesMulticastMacAddress(GPTP_MULTICAST_ADDRESS))
                ni->addMulticastMacAddress(GPTP_MULTICAST_ADDRESS);
        }
        for (auto id : masterPortIds) {
            auto ni = interfaceTable->getInterfaceById(id);
            if (!ni->matchesMulticastMacAddress(GPTP_MULTICAST_ADDRESS))
                ni->addMulticastMacAddress(GPTP_MULTICAST_ADDRESS);
        }

        // NOTE: registerProtocol() is not available in some INET forks -> removed.

        // ---- Domains registration in binder ----
        auto slaveDomainsVec = check_and_cast<cValueArray *>(par("slaveDomains").objectValue())->asIntVector();
        for (int d : slaveDomainsVec) {
            domainNumbers.insert(d);
            binder_->setTranslatorSlave(d, getParentModule()->getName());   // FIXED API
        }

        auto masterDomainsVec = check_and_cast<cValueArray *>(par("masterDomains").objectValue())->asIntVector();
        for (int d : masterDomainsVec) {
            domainNumbers.insert(d);
            binder_->setTranslatorMaster(d, getParentModule()->getName());  // FIXED API
        }

        // bind UDP socket at t=0
        selfMsgBindSocket = new ClockEvent("bindSocket", 106);
        scheduleClockEventAfter(CLOCKTIME_ZERO, selfMsgBindSocket);

        // If this node has a TSN slave port, do pdelay measurement
        if (slavePortId != -1 && TSNPortIds.find(slavePortId) != TSNPortIds.end()) {
            requestMsg = new ClockEvent("requestToSendSync", GPTP_REQUEST_TO_SEND_SYNC);

            selfMsgDelayReq = new ClockEvent("selfMsgPdelay", GPTP_SELF_MSG_PDELAY_REQ);
            scheduleClockEventAfter(par("pdelayInitialOffset"), selfMsgDelayReq);
        }

        WATCH(peerDelay);
        emit(rateRatioSignal, gmRateRatio);
        emit(localTimeSignal, CLOCKTIME_AS_SIMTIME(CLOCKTIME_ZERO));
        emit(timeDifferenceSignal, CLOCKTIME_AS_SIMTIME(CLOCKTIME_ZERO));
    }
}

void Gptp5g::handleSelfMessage(cMessage *msg)
{
    switch (msg->getKind()) {
        case GPTP_SELF_REQ_ANSWER_KIND:
            sendPdelayResp(check_and_cast<GptpReqAnswerEvent *>(msg));
            delete msg;
            break;

        case GPTP_SELF_MSG_PDELAY_REQ:
            sendPdelayReq();
            scheduleClockEventAfter(pdelayInterval, selfMsgDelayReq);
            break;

        case 106:
            socket.setOutputGate(gate("socketOut"));
            socket.bind(L3Address(), localPort);
            break;

        default:
            throw cRuntimeError("Unknown self message (%s)%s, kind=%d",
                msg->getClassName(), msg->getName(), msg->getKind());
    }
}

void Gptp5g::handleMessage(cMessage *msg)
{
    if (msg->isSelfMessage()) {
        handleSelfMessage(msg);
        return;
    }

    auto packet = check_and_cast<Packet *>(msg);

    // packets coming via UDP/5G won't have ingress time tag
    if (!packet->findTag<GptpIngressTimeInd>())
        packet->addTag<GptpIngressTimeInd>()->setArrivalClockTime(clock->getClockTime());

    auto gptp = packet->peekAtFront<GptpBase>();
    if (domainNumbers.find(gptp->getDomainNumber()) == domainNumbers.end()) {
        delete packet;
        return;
    }

    switch (gptp->getMessageType()) {
        case GPTPTYPE_SYNC:
            forwardSync(packet, check_and_cast<const GptpSync *>(gptp.get()));
            break;
        case GPTPTYPE_PDELAY_RESP:
            forwardPdelayResp(packet, check_and_cast<const GptpPdelayResp *>(gptp.get()));
            break;
        case GPTPTYPE_FOLLOW_UP:
            forwardFollowUp(packet, check_and_cast<const GptpFollowUp *>(gptp.get()));
            break;
        case GPTPTYPE_PDELAY_RESP_FOLLOW_UP:
            forwardPdelayRespFollowUp(packet, check_and_cast<const GptpPdelayRespFollowUp *>(gptp.get()));
            break;
        case GPTPTYPE_PDELAY_REQ:
            forwardPdelayReq(packet, check_and_cast<const GptpPdelayReq *>(gptp.get()));
            break;
        default:
            delete packet;
            throw cRuntimeError("Unknown gPTP packet type: %d", (int)gptp->getMessageType());
    }
}

// ===================== TC bookkeeping =====================

void Gptp5g::recordSyncIngress(int domain, uint16_t seq, clocktime_t t)
{
    syncIngressTime[std::make_pair(domain, seq)] = t;
}

void Gptp5g::recordSyncEgress(int domain, uint16_t seq, int outPortId, clocktime_t t)
{
    syncEgressTime[std::make_tuple(domain, seq, outPortId)] = t;
}

clocktime_t Gptp5g::computeResidence(int domain, uint16_t seq, int outPortId)
{
    auto itIn = syncIngressTime.find(std::make_pair(domain, seq));
    if (itIn == syncIngressTime.end())
        return CLOCKTIME_ZERO;

    auto itEg = syncEgressTime.find(std::make_tuple(domain, seq, outPortId));
    if (itEg == syncEgressTime.end())
        return CLOCKTIME_ZERO;

    return (itEg->second >= itIn->second) ? (itEg->second - itIn->second) : CLOCKTIME_ZERO;
}

void Gptp5g::cleanupSyncRecord(int domain, uint16_t seq)
{
    syncIngressTime.erase(std::make_pair(domain, seq));

    for (auto it = syncEgressTime.begin(); it != syncEgressTime.end(); ) {
        int d = std::get<0>(it->first);
        uint16_t s = std::get<1>(it->first);
        if (d == domain && s == seq)
            it = syncEgressTime.erase(it);
        else
            ++it;
    }
}

// ===================== Pdelay send/resp =====================

void Gptp5g::sendPdelayReq()
{
    if (slavePortId == -1)
        return;

    auto packet = new Packet("GptpPdelayReq");
    packet->addTag<MacAddressReq>()->setDestAddress(GPTP_MULTICAST_ADDRESS);

    auto gptp = makeShared<GptpPdelayReq>();
    gptp->setCorrectionField(CLOCKTIME_ZERO);

    PortIdentity portId;
    portId.clockIdentity = clockIdentity;
    portId.portNumber = slavePortId;
    gptp->setSourcePortIdentity(portId);

    lastSentPdelayReqSequenceId = sequenceId++;
    gptp->setSequenceId(lastSentPdelayReqSequenceId);

    packet->insertAtFront(gptp);

    pdelayReqEventEgressTimestamp = clock->getClockTime();
    rcvdPdelayResp = false;

    sendPacketToNIC(packet, slavePortId);
}

void Gptp5g::sendPdelayResp(GptpReqAnswerEvent *req)
{
    int portId = req->getPortId();

    auto packet = new Packet("GptpPdelayResp");
    packet->addTag<MacAddressReq>()->setDestAddress(GPTP_MULTICAST_ADDRESS);

    auto gptp = makeShared<GptpPdelayResp>();
    gptp->setRequestingPortIdentity(req->getSourcePortIdentity());
    gptp->setSequenceId(req->getSequenceId());
    gptp->setRequestReceiptTimestamp(req->getIngressTimestamp());

    packet->insertAtFront(gptp);
    sendPacketToNIC(packet, portId);
}

void Gptp5g::sendPdelayRespFollowUp(int portId, const GptpPdelayResp *resp)
{
    auto packet = new Packet("GptpPdelayRespFollowUp");
    packet->addTag<MacAddressReq>()->setDestAddress(GPTP_MULTICAST_ADDRESS);

    auto gptp = makeShared<GptpPdelayRespFollowUp>();
    gptp->setResponseOriginTimestamp(clock->getClockTime());
    gptp->setRequestingPortIdentity(resp->getRequestingPortIdentity());
    gptp->setSequenceId(resp->getSequenceId());

    packet->insertAtFront(gptp);
    sendPacketToNIC(packet, portId);
}

// ===================== Send primitives =====================

void Gptp5g::sendPacketToNIC(Packet *packet, int portId)
{
    auto ni = interfaceTable->getInterfaceById(portId);
    EV_INFO << "Sending " << packet << " to output interface = " << ni->getInterfaceName() << ".\n";

    packet->addTag<InterfaceReq>()->setInterfaceId(portId);
    packet->addTag<PacketProtocolTag>()->setProtocol(&Protocol::gptp);
    packet->addTag<DispatchProtocolInd>()->setProtocol(&Protocol::gptp);

#if HAS_DISPATCH_PROTOCOL_REQ
    auto protocol = ni->getProtocol();
    if (protocol != nullptr)
        packet->addTagIfAbsent<DispatchProtocolReq>()->setProtocol(protocol);
    else
        packet->removeTagIfPresent<DispatchProtocolReq>();
#endif

    send(packet, "socketOut");
}

void Gptp5g::sendPacketFromDSTT(Packet *packet, int portId)
{
    auto ni = interfaceTable->getInterfaceById(portId);
    EV_INFO << "Sending " << packet << " to output interface = " << ni->getInterfaceName() << ".\n";

    packet->removeTagIfPresent<InterfaceReq>();
    packet->removeTagIfPresent<PacketProtocolTag>();
    packet->removeTagIfPresent<DispatchProtocolInd>();

    packet->addTag<InterfaceReq>()->setInterfaceId(portId);
    packet->addTag<PacketProtocolTag>()->setProtocol(&Protocol::gptp);
    packet->addTag<DispatchProtocolInd>()->setProtocol(&Protocol::gptp);

#if HAS_DISPATCH_PROTOCOL_REQ
    auto protocol = ni->getProtocol();
    if (protocol != nullptr)
        packet->addTagIfAbsent<DispatchProtocolReq>()->setProtocol(protocol);
    else
        packet->removeTagIfPresent<DispatchProtocolReq>();
#endif

    // If sending to 5G, use UDP socket
    if (portId == fiveGPortId) {
        L3Address destAddr;
        L3AddressResolver().tryResolve("NSTT", destAddr);
        emit(packetSentSignal, packet);
        socket.sendTo(packet, destAddr, destPort);
    }
    else {
        send(packet, "socketOut");
    }
}

void Gptp5g::sendPacketFromNSTT(Packet *packet, int /*incomingNicId*/, int domainNumber)
{
    packet->removeTagIfPresent<InterfaceReq>();
    packet->removeTagIfPresent<PacketProtocolTag>();
    packet->removeTagIfPresent<DispatchProtocolInd>();

    packet->addTag<PacketProtocolTag>()->setProtocol(&Protocol::gptp);
    packet->addTag<DispatchProtocolInd>()->setProtocol(&Protocol::gptp);

    L3Address destAddr;

    // FIX: binder returns vector<string>, not vector<const char*>
    const auto targets = binder_->getTranslatorSlaves(domainNumber);

    for (const auto& address : targets) {
        if (address == "NSTT") {
            for (auto TSNPortId : TSNPortIds) {
                auto p = packet->dup();
                p->addTag<InterfaceReq>()->setInterfaceId(TSNPortId);
                send(p, "socketOut");
            }
        }
        else {
            auto p = packet->dup();
            p->addTag<InterfaceReq>()->setInterfaceId(fiveGPortId);
            L3AddressResolver().tryResolve(address.c_str(), destAddr);
            emit(packetSentSignal, p);
            socket.sendTo(p, destAddr, destPort);
        }
    }

    delete packet;
}

// ===================== Forwarding logic =====================

void Gptp5g::forwardSync(Packet *packet, const GptpSync *gptp)
{
    const int domain = gptp->getDomainNumber();
    const uint16_t seq = gptp->getSequenceId();

    auto tIn = packet->getTag<GptpIngressTimeInd>()->getArrivalClockTime();
    recordSyncIngress(domain, seq, tIn);

    auto copyPacket = new Packet("GptpSync");
    copyPacket->addTag<MacAddressReq>()->setDestAddress(GPTP_MULTICAST_ADDRESS);

    auto copyGptp = makeShared<GptpSync>();
    copyGptp->setDomainNumber(domain);
    copyGptp->setSequenceId(seq);

    copyPacket->insertAtFront(copyGptp);
    delete packet;

    if (translatorType == DS_TT) {
        for (auto portId : masterPortIds)
            sendPacketFromDSTT(copyPacket->dup(), portId);
        delete copyPacket;
    }
    else if (translatorType == NS_TT) {
        sendPacketFromNSTT(copyPacket, -1, domain);
    }
    else {
        delete copyPacket;
        throw cRuntimeError("Unknown translatorType");
    }
}

void Gptp5g::forwardFollowUp(Packet *packet, const GptpFollowUp *gptp)
{
    const int domain = gptp->getDomainNumber();
    const uint16_t seq = gptp->getSequenceId();

    const auto inPreciseOrigin = gptp->getPreciseOriginTimestamp();
    const auto inCorrection = gptp->getCorrectionField();
    const auto inRateRatio = gptp->getFollowUpInformationTLV().getRateRatio();

    delete packet;

    if (translatorType == DS_TT) {
        for (auto outPort : masterPortIds) {
            clocktime_t residence = computeResidence(domain, seq, outPort);

            auto outPacket = new Packet("GptpFollowUp");
            outPacket->addTag<MacAddressReq>()->setDestAddress(GPTP_MULTICAST_ADDRESS);

            auto outGptp = makeShared<GptpFollowUp>();
            outGptp->setDomainNumber(domain);
            outGptp->setSequenceId(seq);
            outGptp->setPreciseOriginTimestamp(inPreciseOrigin);
            outGptp->getFollowUpInformationTLVForUpdate().setRateRatio(inRateRatio);
            outGptp->setCorrectionField(inCorrection + residence);

            outPacket->insertAtFront(outGptp);
            sendPacketFromDSTT(outPacket, outPort);
        }
        cleanupSyncRecord(domain, seq);
    }
    else if (translatorType == NS_TT) {
        for (auto outPort : TSNPortIds) {
            clocktime_t residence = computeResidence(domain, seq, outPort);

            auto outPacket = new Packet("GptpFollowUp");
            outPacket->addTag<MacAddressReq>()->setDestAddress(GPTP_MULTICAST_ADDRESS);

            auto outGptp = makeShared<GptpFollowUp>();
            outGptp->setDomainNumber(domain);
            outGptp->setSequenceId(seq);
            outGptp->setPreciseOriginTimestamp(inPreciseOrigin);
            outGptp->getFollowUpInformationTLVForUpdate().setRateRatio(inRateRatio);
            outGptp->setCorrectionField(inCorrection + residence);

            outPacket->insertAtFront(outGptp);
            sendPacketToNIC(outPacket, outPort);
        }

        clocktime_t residence5g = computeResidence(domain, seq, fiveGPortId);

        auto outPacket5g = new Packet("GptpFollowUp");
        outPacket5g->addTag<MacAddressReq>()->setDestAddress(GPTP_MULTICAST_ADDRESS);

        auto outGptp5g = makeShared<GptpFollowUp>();
        outGptp5g->setDomainNumber(domain);
        outGptp5g->setSequenceId(seq);
        outGptp5g->setPreciseOriginTimestamp(inPreciseOrigin);
        outGptp5g->getFollowUpInformationTLVForUpdate().setRateRatio(inRateRatio);
        outGptp5g->setCorrectionField(inCorrection + residence5g);

        outPacket5g->insertAtFront(outGptp5g);

        // FIX: binder returns vector<string>
        const auto targets = binder_->getTranslatorSlaves(domain);

        L3Address destAddr;
        for (const auto& address : targets) {
            if (address == "NSTT")
                continue;
            auto p = outPacket5g->dup();
            p->addTagIfAbsent<InterfaceReq>()->setInterfaceId(fiveGPortId);
            L3AddressResolver().tryResolve(address.c_str(), destAddr);
            emit(packetSentSignal, p);
            socket.sendTo(p, destAddr, destPort);
        }
        delete outPacket5g;

        cleanupSyncRecord(domain, seq);
    }
    else {
        throw cRuntimeError("Unknown translatorType");
    }
}

void Gptp5g::forwardPdelayReq(Packet *packet, const GptpPdelayReq *gptp)
{
    auto resp = new GptpReqAnswerEvent("selfMsgPdelayResp", GPTP_SELF_REQ_ANSWER_KIND);
    resp->setPortId(packet->getTag<InterfaceInd>()->getInterfaceId());
    resp->setIngressTimestamp(packet->getTag<GptpIngressTimeInd>()->getArrivalClockTime());
    resp->setSourcePortIdentity(gptp->getSourcePortIdentity());
    resp->setSequenceId(gptp->getSequenceId());

    scheduleClockEventAfter(pDelayReqProcessingTime, resp);
    delete packet;
}

void Gptp5g::forwardPdelayResp(Packet *packet, const GptpPdelayResp *gptp)
{
    if (gptp->getRequestingPortIdentity().clockIdentity != clockIdentity ||
        gptp->getRequestingPortIdentity().portNumber != slavePortId) {
        EV_WARN << "GptpPdelayResp arrived with invalid PortIdentity, dropped\n";
        delete packet;
        return;
    }
    if (gptp->getSequenceId() != lastSentPdelayReqSequenceId) {
        EV_WARN << "GptpPdelayResp arrived with invalid sequence ID, dropped\n";
        delete packet;
        return;
    }

    rcvdPdelayResp = true;
    pdelayRespEventIngressTimestamp = packet->getTag<GptpIngressTimeInd>()->getArrivalClockTime();
    peerRequestReceiptTimestamp = gptp->getRequestReceiptTimestamp();
    peerResponseOriginTimestamp = CLOCKTIME_ZERO;

    delete packet;
}

void Gptp5g::forwardPdelayRespFollowUp(Packet *packet, const GptpPdelayRespFollowUp *gptp)
{
    if (!rcvdPdelayResp) {
        EV_WARN << "GptpPdelayRespFollowUp arrived without GptpPdelayResp, dropped\n";
        delete packet;
        return;
    }
    if (gptp->getRequestingPortIdentity().clockIdentity != clockIdentity ||
        gptp->getRequestingPortIdentity().portNumber != slavePortId) {
        EV_WARN << "GptpPdelayRespFollowUp arrived with invalid PortIdentity, dropped\n";
        delete packet;
        return;
    }
    if (gptp->getSequenceId() != lastSentPdelayReqSequenceId) {
        EV_WARN << "GptpPdelayRespFollowUp arrived with invalid sequence ID, dropped\n";
        delete packet;
        return;
    }

    peerResponseOriginTimestamp = gptp->getResponseOriginTimestamp();

    if (oldPeerResponseOriginTimestamp == -1) {
        gmRateRatio = 1.0;
    }
    else {
        auto denom = (oldPdelayRespEventIngressTimestamp - pdelayRespEventIngressTimestamp);
        if (denom == CLOCKTIME_ZERO)
            gmRateRatio = 1.0;
        else
            gmRateRatio = (oldPeerResponseOriginTimestamp - peerResponseOriginTimestamp) / denom;
    }

    peerDelay =
        (gmRateRatio * (pdelayRespEventIngressTimestamp - pdelayReqEventEgressTimestamp) -
         (peerResponseOriginTimestamp - peerRequestReceiptTimestamp)) / 2.0;

    oldPdelayRespEventIngressTimestamp = pdelayRespEventIngressTimestamp;
    oldPeerResponseOriginTimestamp = peerResponseOriginTimestamp;

    emit(peerDelaySignal, CLOCKTIME_AS_SIMTIME(peerDelay));

    delete packet;
}

// ===================== Timestamp hooks =====================

const GptpBase *Gptp5g::extractGptpHeader(Packet *packet)
{
    b offset;

    auto protocol = packet->getTag<PacketProtocolTag>()->getProtocol();
    if (*protocol != Protocol::ethernetPhy)
        return nullptr;

    const auto& ethPhyHeader = packet->peekAtFront<physicallayer::EthernetPhyHeader>();
    const auto& ethMacHeader = packet->peekDataAt<EthernetMacHeader>(ethPhyHeader->getChunkLength());

    offset = ethPhyHeader->getChunkLength() + ethMacHeader->getChunkLength();

    if (ethMacHeader->getTypeOrLength() == ETHERTYPE_IPv4) {
        const auto& ipv4Header = packet->peekDataAt<Ipv4Header>(offset);
        const auto& udpHeader = packet->peekDataAt<UdpHeader>(offset + ipv4Header->getChunkLength());
        offset = offset + udpHeader->getChunkLength() + ipv4Header->getChunkLength();
    }
    else if (ethMacHeader->getTypeOrLength() != ETHERTYPE_GPTP) {
        return nullptr;
    }

    return packet->peekDataAt<GptpBase>(offset).get();
}

void Gptp5g::receiveSignal(cComponent *source, simsignal_t simSignal, cObject *obj, cObject *details)
{
    Enter_Method("%s", cComponent::getSignalName(simSignal));

    if (simSignal != receptionEndedSignal && simSignal != transmissionEndedSignal)
        return;

    auto ethernetSignal = check_and_cast<cPacket *>(obj);
    auto packet = check_and_cast_nullable<Packet *>(ethernetSignal->getEncapsulatedPacket());
    if (!packet)
        return;

    auto gptp = extractGptpHeader(packet);
    if (!gptp)
        return;

    if (domainNumbers.find(gptp->getDomainNumber()) == domainNumbers.end())
        return;

    if (simSignal == receptionEndedSignal) {
        auto now = clock->getClockTime();
        packet->addTagIfAbsent<GptpIngressTimeInd>()->setArrivalClockTime(now);

        if (gptp->getMessageType() == GPTPTYPE_SYNC) {
            recordSyncIngress(gptp->getDomainNumber(), gptp->getSequenceId(), now);
        }
    }
    else if (simSignal == transmissionEndedSignal) {
        handleDelayOrSendFollowUp(gptp, source);
    }
}

void Gptp5g::handleDelayOrSendFollowUp(const GptpBase *gptp, cComponent *source)
{
    int portId = getContainingNicModule(check_and_cast<cModule *>(source))->getInterfaceId();

    switch (gptp->getMessageType()) {
        case GPTPTYPE_PDELAY_REQ:
            pdelayReqEventEgressTimestamp = clock->getClockTime();
            break;

        case GPTPTYPE_PDELAY_RESP: {
            auto gptpResp = check_and_cast<const GptpPdelayResp *>(gptp);
            sendPdelayRespFollowUp(portId, gptpResp);
            break;
        }

        case GPTPTYPE_SYNC:
            recordSyncEgress(gptp->getDomainNumber(), gptp->getSequenceId(), portId, clock->getClockTime());
            break;

        default:
            break;
    }
}

} // namespace inet

