package lobby

import (
	"crypto/ecdsa"
	"crypto/elliptic"
	"crypto/rand"
	"crypto/tls"
	"crypto/x509"
	"encoding/pem"
	"io"
	"math/big"
	"net"
	"os"
	"strings"
	"testing"
	"time"

	"openemery.org/online/internal/wire"
)

func directory(t *testing.T) wire.Endpoint {
	t.Helper()
	key, err := ecdsa.GenerateKey(elliptic.P256(), rand.Reader)
	if err != nil {
		t.Fatal(err)
	}
	cert := &x509.Certificate{SerialNumber: big.NewInt(1), IPAddresses: []net.IP{net.IPv4(127, 0, 0, 1)}, NotBefore: time.Now().Add(-time.Minute), NotAfter: time.Now().Add(time.Hour)}
	der, err := x509.CreateCertificate(rand.Reader, cert, cert, &key.PublicKey, key)
	if err != nil {
		t.Fatal(err)
	}
	path := t.TempDir() + "/test.pem"
	if err = os.WriteFile(path, pem.EncodeToMemory(&pem.Block{Type: "CERTIFICATE", Bytes: der}), 0600); err != nil {
		t.Fatal(err)
	}
	listener, err := tls.Listen("tcp4", "127.0.0.1:0", &tls.Config{Certificates: []tls.Certificate{{Certificate: [][]byte{der}, PrivateKey: key}}, NextProtos: []string{wire.Version}})
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { listener.Close() })
	go New("", 1<<24).Serve(listener)
	return wire.Endpoint{Address: listener.Addr().String(), CA: path}
}
func register(t *testing.T, e wire.Endpoint, private bool) (wire.Room, net.Conn) {
	t.Helper()
	token := wire.Token()
	info := wire.Room{ID: wire.ID(token), Name: "Room", Map: "flat", Protocol: 33, Pin: strings.Repeat("a", 64), Private: private, Locked: true, Players: 1}
	c, err := e.Dial(wire.Message{Op: "host", Owner: token, Room: &info})
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { c.Close() })
	if m, err := wire.Read(c); err != nil || m.Op != "registered" {
		t.Fatalf("registration: %v", err)
	}
	return info, c
}
func TestDirectory(t *testing.T) {
	e := directory(t)
	pub, ctrl := register(t, e, false)
	private, _ := register(t, e, true)
	list, err := e.Request(wire.Message{Op: "list"})
	if err != nil || len(list.Rooms) != 1 || list.Rooms[0] != pub || !list.Rooms[0].Locked || list.Owner != "" {
		t.Fatal("incorrect public list", err)
	}
	match, err := e.Request(wire.Message{Op: "lookup", ID: private.ID})
	if err != nil || match.Room == nil || *match.Room != private {
		t.Fatal("missing private room", err)
	}
	if _, err = e.Request(wire.Message{Op: "lookup", ID: wire.Token()}); err == nil {
		t.Fatal("invalid invitation accepted")
	}
	if _, err = e.Request(wire.Message{Op: "host", Owner: wire.Token(), Room: &pub}); err == nil {
		t.Fatal("room hijack")
	}
	guest, err := e.Dial(wire.Message{Op: "join", ID: pub.ID, IP: "192.0.2.1"})
	if err != nil {
		t.Fatal(err)
	}
	defer guest.Close()
	invite, err := wire.Read(ctrl)
	if err != nil || invite.IP != "127.0.0.1" || !wire.Hex(invite.Ticket, 48) {
		t.Fatal("bad introduction", err)
	}
	accept := wire.Message{Op: "accept", Ticket: invite.Ticket}
	host, err := e.Dial(accept)
	if err != nil {
		t.Fatal(err)
	}
	defer host.Close()
	for _, c := range []net.Conn{guest, host} {
		if m, err := wire.Read(c); err != nil || m.Op != "paired" {
			t.Fatal("pairing", err)
		}
	}
	if _, err = e.Request(accept); err == nil {
		t.Fatal("ticket replay")
	}
	for _, pair := range [][2]net.Conn{{host, guest}, {guest, host}} {
		if _, err := pair[0].Write([]byte("payload")); err != nil {
			t.Fatal(err)
		}
		var data [7]byte
		if _, err := io.ReadFull(pair[1], data[:]); err != nil || string(data[:]) != "payload" {
			t.Fatal("relay", err)
		}
	}
	ctrl.Close()
	for i := 0; i < 20; i++ {
		if list, err = e.Request(wire.Message{Op: "list"}); err == nil && len(list.Rooms) == 0 {
			return
		}
		time.Sleep(10 * time.Millisecond)
	}
	t.Fatal("closed host still listed")
}
func TestBudget(t *testing.T) {
	path := t.TempDir() + "/quota"
	b := budget{path: path, limit: 10}
	if !b.take(6) || b.take(5) || !b.take(4) {
		t.Fatal("bad allowance")
	}
	restarted := budget{path: path, limit: 10}
	if restarted.take(1) {
		t.Fatal("quota reset after restart")
	}
}
