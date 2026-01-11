#include "SinrAwareMobilityController.h"
#include <fstream>
#include <sstream>
#include <sys/stat.h> // mkdir
#include <sys/types.h>

namespace simu5g {

Define_Module(SinrAwareMobilityController);

// 文件输出流
std::ofstream speedFile;

void SinrAwareMobilityController::initialize()
{
    // 参数读取
    gammaLow  = par("gammaLow");
    gammaHigh = par("gammaHigh");
    vMin      = par("vMin");
    vMax      = par("vMax");
    alpha     = par("alpha");

    // 获取 mobility 子模块
    mobility = getParentModule()->getSubmodule("mobility");
    if (!mobility)
        throw cRuntimeError("mobility submodule not found");

    // 注册向量信号
    speedSignal = registerSignal("ueSpeed");

    // 构建 results 目录
    std::string resultsDir = "results";
    struct stat st = {0};
    if (stat(resultsDir.c_str(), &st) == -1) {
        mkdir(resultsDir.c_str(), 0755);
        EV << "Created results directory: " << resultsDir << "\n";
    }

    // 打开 CSV 文件
    std::string filename = resultsDir + "/ue_speed.csv";
    speedFile.open(filename);
    if (!speedFile.is_open())
        throw cRuntimeError("Cannot open speed CSV file");

    // 写入 CSV 表头
    speedFile << "time,speed\n";
    EV << "Speed CSV file opened: " << filename << "\n";

    // -----------------------------
    // 订阅 UE PHY 的 SINR 信号
    // -----------------------------
    cModule* ueNic = getParentModule()->getSubmodule("cellularNic");
    if (!ueNic)
        throw cRuntimeError("cellularNic submodule not found");

    cModule* uePhy = ueNic->getSubmodule("nrPhy"); // NR PHY 层
    if (!uePhy)
        throw cRuntimeError("nrPhy submodule not found in cellularNic");

    uePhy->subscribe("sinr", this); // 订阅 PHY 发出的 SINR 信号
    EV << "Subscribed to UE PHY SINR signal.\n";
}

void SinrAwareMobilityController::receiveSignal(
    cComponent* source, simsignal_t, double sinr, cObject *)
{
    double curSpeed = mobility->par("speed").doubleValue();

    // 根据 SINR 计算目标速度
    double targetSpeed = curSpeed;
    if (sinr < gammaLow)
        targetSpeed = vMin;
    else if (sinr > gammaHigh)
        targetSpeed = vMax;

    double newSpeed = (1 - alpha) * curSpeed + alpha * targetSpeed;

    // 更新模块速度
    mobility->par("speed").setDoubleValue(newSpeed);

    // 发射信号到向量
    emit(speedSignal, newSpeed);

    // 写入 CSV 文件
    if (speedFile.is_open()) {
        speedFile << simTime() << "," << newSpeed << "\n";
        speedFile.flush();
    }

    EV << "receiveSignal triggered from " << source->getFullPath()
       << ", SINR=" << sinr << ", speed=" << newSpeed << "\n";
}

void SinrAwareMobilityController::finish()
{
    if (speedFile.is_open()) {
        speedFile.close();
        EV << "Speed CSV file closed.\n";
    }
}

} // namespace simu5g


