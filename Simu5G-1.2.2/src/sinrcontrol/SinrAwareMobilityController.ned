package simu5g.sinrcontrol;

simple SinrAwareMobilityController
{
    parameters:
        double gammaLow  = default(5);
        double gammaHigh = default(25);
        double vMin      = default(500);
        double vMax      = default(500);
        double alpha     = default(0.2);
        @display("i=block/control");
}
