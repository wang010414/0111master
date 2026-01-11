#pragma once

#include <omnetpp.h>
#include "inet/common/INETDefs.h"

using namespace omnetpp;

namespace simu5g {

class SinrAwareMobilityController : public cSimpleModule, public cListener
{
  protected:
    cModule *mobility = nullptr;   // UE 的 mobility 子模块

    double gammaLow;
    double gammaHigh;
    double vMin;
    double vMax;
    double alpha;
    virtual void finish() override;

    // 新增：记录速度的信号
    simsignal_t speedSignal;

  protected:
    // 初始化参数和订阅 SINR 信号
    virtual void initialize() override;

    // 接收 SINR 信号并更新速度
    virtual void receiveSignal(cComponent *source, simsignal_t signalID,
                               double value, cObject *details) override;
};

} // namespace simu5g
