/*
 * BinderTSN5G.h
 *
 *  Created on: Apr 4, 2024
 *      Author: sergio
 */
#ifndef SRC_COMMON_BINDERTSN5G_H_
#define SRC_COMMON_BINDERTSN5G_H_

#include <omnetpp.h>
#include <map>
#include <set>
#include <string>

#include "common/binder/Binder.h"   // simu5g binder

class BinderTSN5G : public Binder
{
  public:
    // gptpDomain -> set of translator slave IPs (string, not const char*)
    std::map<int, std::set<std::string>> translatorSlaves;
    // gptpDomain -> translator master IP
    std::map<int, std::string> translatorMaster;

  public:
    void setTranslatorSlave(int gptpDomain, const std::string& address);
    std::set<std::string> getTranslatorSlaves(int gptpDomain) const;

    void setTranslatorMaster(int gptpDomain, const std::string& address);
    std::string getTranslatorMaster(int gptpDomain) const;
};

#endif /* SRC_COMMON_BINDERTSN5G_H_ */
