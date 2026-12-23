// PurrRelay's server for clients from before LiteNetLib 2 needs a package that is not here. Ours is not one
// of them.

namespace PurrLay;

public sealed class UdpServerV1 : IUdpServer
{
    public UdpServerV1(int port, UdpServerCallbacks callbacks) { }
    public void SendOne(int connId, ReadOnlySpan<byte> data, byte deliveryMethod) { }
    public void KickClient(int connId) { }
}
