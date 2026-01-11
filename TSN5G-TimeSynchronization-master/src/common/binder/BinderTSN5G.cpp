#include "BinderTSN5G.h"

Define_Module(BinderTSN5G);

void BinderTSN5G::setTranslatorSlave(int gptpDomain, const std::string& address)
{
    translatorSlaves[gptpDomain].insert(address);
}

std::set<std::string> BinderTSN5G::getTranslatorSlaves(int gptpDomain) const
{
    auto it = translatorSlaves.find(gptpDomain);
    if (it == translatorSlaves.end())
        return {};
    return it->second;
}

void BinderTSN5G::setTranslatorMaster(int gptpDomain, const std::string& address)
{
    translatorMaster[gptpDomain] = address;
}

std::string BinderTSN5G::getTranslatorMaster(int gptpDomain) const
{
    auto it = translatorMaster.find(gptpDomain);
    if (it == translatorMaster.end())
        return "";
    return it->second;
}
