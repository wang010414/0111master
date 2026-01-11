//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU Lesser General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
// 
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU Lesser General Public License for more details.
// 
// You should have received a copy of the GNU Lesser General Public License
// along with this program.  If not, see http://www.gnu.org/licenses/.
// 

package src.gPTP;

import inet.linklayer.ieee8021as.IGptp;

simple Gptp5g like IGptp
{
    parameters:
        string clockModule = default("");
        string interfaceTableModule;
        string gptpNodeType = default("BRIDGE_NODE");
        string translatorType = default("DS_TT");
        string TSNPort = default("eth1");
        string fiveGPort = default("eth0");

        object slaveDomains = default([]);
        object masterDomains = default([]);

        double correctionField @unit(s) = default(0s);
        double syncInterval @unit(s) = default(0.125s);
        double pdelayInterval @unit(s) = default(1s);
        double syncInitialOffset @unit(s) = default(syncInterval);
        double pdelayInitialOffset @unit(s) = default(0s);

        double pDelayReqProcessingTime @unit(s) @volatile = default(8us);

        int destPort = default(9000);
        int localPort = default(9000);

        string slavePort = default("");
        object masterPorts = default([]);

        @class(Gptp5g);
        @display("i=block/timer");

    gates:
        input socketIn;
        output socketOut;
}

