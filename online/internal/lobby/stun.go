package lobby

import (
	"github.com/pion/stun/v4"
	"golang.org/x/time/rate"
	"net"
)

// Only answer STUN Binding Requests. There is no public allocation API.
func STUN(socket *net.UDPConn) error {
	var sources sources
	global := rate.NewLimiter(100, 100)
	buf := make([]byte, 1024)
	for {
		n, addr, err := socket.ReadFromUDP(buf)
		if err != nil {
			return err
		}
		if n < 20 || n == len(buf) || !stun.IsMessage(buf[:n]) || addr.Port < 1024 || !addr.IP.IsGlobalUnicast() || !global.Allow() || !sources.allow(addr.IP.String(), 10, 20) {
			continue
		}
		msg := stun.Message{Raw: buf[:n]}
		if msg.Decode() != nil || msg.Type != stun.BindingRequest {
			continue
		}
		reply, err := stun.Build(stun.NewTransactionIDSetter(msg.TransactionID), stun.BindingSuccess, &stun.XORMappedAddress{IP: addr.IP, Port: addr.Port}, stun.Fingerprint)
		if err == nil {
			socket.WriteToUDP(reply.Raw, addr)
		}
	}
}
