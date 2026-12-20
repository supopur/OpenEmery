// Package link transports the viewer's encrypted byte stream over either a
// reliable ordered WebRTC data channel or the already paired TLS connections.
package link

import (
	"errors"
	"fmt"
	"io"
	"net"
	"sync"
	"time"

	"github.com/pion/ice/v4"
	"github.com/pion/webrtc/v4"
	"openemery.org/online/internal/wire"
)

type Route struct {
	io.ReadWriteCloser
	Direct bool
	pc     *webrtc.PeerConnection
}

func (r *Route) Close() error {
	if r.pc != nil {
		return r.pc.Close()
	}
	return r.ReadWriteCloser.Close()
}
func (r *Route) String() string {
	if !r.Direct {
		return "relay"
	}
	if pair, ok := r.pc.SCTP().Transport().ICETransport().GetSelectedCandidatePairStats(); ok && pair.CurrentRoundTripTime > 0 {
		return fmt.Sprintf("direct (ICE RTT %.0f ms)", pair.CurrentRoundTripTime*1000)
	}
	return "direct"
}

type peer struct {
	pc     *webrtc.PeerConnection
	opened chan io.ReadWriteCloser
	failed chan struct{}
}

func newPeer(stun string) (*peer, error) {
	var se webrtc.SettingEngine
	se.DetachDataChannels()
	se.EnableDataChannelBlockWrite(true)
	se.SetSCTPMaxMessageSize(16 << 10)
	se.SetSTUNGatherTimeout(1200 * time.Millisecond)
	se.SetICETimeouts(5*time.Second, 9*time.Second, 2*time.Second)
	se.SetICEMulticastDNSMode(ice.MulticastDNSModeDisabled)
	se.SetNetworkTypes([]webrtc.NetworkType{webrtc.NetworkTypeUDP4, webrtc.NetworkTypeUDP6})
	se.SetRemoteIPFilter(func(ip net.IP) bool { return ip.IsGlobalUnicast() })
	cfg := webrtc.Configuration{}
	if stun != "" {
		cfg.ICEServers = []webrtc.ICEServer{{URLs: []string{"stun:" + stun}}}
	}
	pc, err := webrtc.NewAPI(webrtc.WithSettingEngine(se)).NewPeerConnection(cfg)
	if err != nil {
		return nil, err
	}
	p := &peer{pc: pc, opened: make(chan io.ReadWriteCloser, 1), failed: make(chan struct{})}
	var once sync.Once
	pc.OnConnectionStateChange(func(state webrtc.PeerConnectionState) {
		if state == webrtc.PeerConnectionStateFailed || state == webrtc.PeerConnectionStateClosed {
			once.Do(func() { close(p.failed) })
		}
	})
	return p, nil
}
func (p *peer) attach(dc *webrtc.DataChannel) {
	if dc.Label() != "game" || !dc.Ordered() || dc.MaxRetransmits() != nil || dc.MaxPacketLifeTime() != nil {
		dc.Close()
		return
	}
	dc.OnOpen(func() {
		stream, err := dc.Detach()
		if err != nil {
			return
		}
		select {
		case p.opened <- stream:
		default:
			stream.Close()
		}
	})
}
func (p *peer) local(remote string) (string, error) {
	var d webrtc.SessionDescription
	var err error
	if remote == "" {
		dc, err := p.pc.CreateDataChannel("game", nil)
		if err != nil {
			return "", err
		}
		p.attach(dc)
		d, err = p.pc.CreateOffer(nil)
		if err != nil {
			return "", err
		}
	} else {
		p.pc.OnDataChannel(p.attach)
		if err = p.pc.SetRemoteDescription(webrtc.SessionDescription{Type: webrtc.SDPTypeOffer, SDP: remote}); err != nil {
			return "", err
		}
		d, err = p.pc.CreateAnswer(nil)
		if err != nil {
			return "", err
		}
	}
	done := webrtc.GatheringCompletePromise(p.pc)
	if err = p.pc.SetLocalDescription(d); err != nil {
		return "", err
	}
	select {
	case <-done:
	case <-time.After(1500 * time.Millisecond):
	}
	return p.pc.LocalDescription().SDP, nil
}

func (p *peer) wait() io.ReadWriteCloser {
	select {
	case ch := <-p.opened:
		return ch
	case <-p.failed:
	case <-time.After(3 * time.Second):
	}
	return nil
}

// The guest offers first. Both parties explicitly agree on the route before
// switching framing. A failed ICE attempt never consumes the first TLS bytes.
func Negotiate(c net.Conn, guest, force bool, stun string) (route *Route, err error) {
	c.SetDeadline(time.Now().Add(9 * time.Second))
	var p *peer
	defer func() {
		if route == nil || !route.Direct {
			if p != nil {
				p.pc.Close()
			}
		}
		if route == nil || route.Direct {
			c.Close()
		} else {
			c.SetDeadline(time.Time{})
		}
	}()
	relay := &Route{ReadWriteCloser: c}
	var m wire.Message
	if !guest {
		m, err = wire.Read(c)
		if err != nil {
			return nil, err
		}
		if m.Op == "relay" {
			if err = wire.Write(c, wire.Message{Op: "relay"}); err != nil {
				return nil, err
			}
			return relay, nil
		}
		if m.Op != "offer" || m.SDP == "" {
			return nil, errors.New("invalid peer offer")
		}
	}
	var sdp string
	if !force {
		p, err = newPeer(stun)
		if err == nil {
			sdp, err = p.local(m.SDP)
		}
	}
	if force || err != nil {
		if err = wire.Write(c, wire.Message{Op: "relay"}); err != nil {
			return nil, err
		}
		if guest {
			if m, err = wire.Read(c); err != nil || m.Op != "relay" {
				return nil, errors.New("relay negotiation failed")
			}
		}
		return relay, nil
	}
	if guest {
		if err = wire.Write(c, wire.Message{Op: "offer", SDP: sdp}); err != nil {
			return nil, err
		}
		m, err = wire.Read(c)
		if err != nil {
			return nil, err
		}
		if m.Op == "relay" {
			return relay, nil
		}
		if m.Op != "answer" {
			return nil, errors.New("invalid peer answer")
		}
		err = p.pc.SetRemoteDescription(webrtc.SessionDescription{Type: webrtc.SDPTypeAnswer, SDP: m.SDP})
	} else {
		if err = wire.Write(c, wire.Message{Op: "answer", SDP: sdp}); err != nil {
			return nil, err
		}
	}
	var stream io.ReadWriteCloser
	if err == nil {
		stream = p.wait()
	}
	if !guest {
		m, err = wire.Read(c)
		if err != nil {
			return nil, err
		}
		if m.Op != "direct" {
			stream = nil
		}
	}
	decision := "relay"
	if stream != nil {
		decision = "direct"
	}
	if err = wire.Write(c, wire.Message{Op: decision}); err != nil {
		return nil, err
	}
	if guest {
		m, err = wire.Read(c)
		if err != nil {
			return nil, err
		}
		if m.Op != "direct" {
			stream = nil
		}
	}
	if stream == nil {
		return relay, nil
	}
	return &Route{ReadWriteCloser: stream, Direct: true, pc: p.pc}, nil
}

// Use a fixed chunk size below the SCTP limit. Avoid TCPConn.WriteTo and
// ReadFrom optimizations that bypass io.CopyBuffer's requested message size.
func Bridge(local net.Conn, route *Route) {
	done := make(chan struct{}, 2)
	pump := func(dst io.Writer, src io.Reader) {
		io.CopyBuffer(struct{ io.Writer }{dst}, struct{ io.Reader }{src}, make([]byte, 16<<10))
		done <- struct{}{}
	}
	go pump(local, route)
	go pump(route, local)
	<-done
	local.Close()
	route.Close()
	<-done
}
