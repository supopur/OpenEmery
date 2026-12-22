// Package wire is the bounded control protocol. Never use a streaming JSON
// decoder here: it can read past the final message into the encrypted game.
package wire

import (
	"crypto/rand"
	"crypto/sha256"
	"crypto/tls"
	"crypto/x509"
	_ "embed"
	"encoding/binary"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"net"
	"os"
	"time"
	"unicode"
	"unicode/utf8"
)

const Default = "play.nazev.eu:8443"
const Address = "82.70.237.49:8443"
const Version = "oe/1"
const MaxFrame = 64 * 1024

//go:embed official.pem
var official []byte

type Room struct {
	ID, Name, Map, Mods, Pin string
	Protocol, Players        int
	Locked, Private          bool
}

// The room ID is a capability for unlisted rooms. The owner credential is
// independent of the installation key. Never serialize it in a listing.
func Token() string { var b [24]byte; rand.Read(b[:]); return hex.EncodeToString(b[:]) }
func ID(owner string) string {
	h := sha256.Sum256([]byte("OpenEmery room v1 " + owner))
	return hex.EncodeToString(h[:16])
}

// Source is the key for per-client limits: an IPv4 address, or an IPv6 /64,
// which a single client usually controls as a whole.
func Source(ip string) string {
	parsed := net.ParseIP(ip)
	if parsed == nil || parsed.To4() != nil {
		return ip
	}
	return parsed.Mask(net.CIDRMask(64, 128)).String()
}

func Hex(s string, length int) bool {
	if len(s) != length {
		return false
	}
	_, err := hex.DecodeString(s)
	return err == nil
}
func Text(s string, n int) bool {
	if len(s) > n || !utf8.ValidString(s) {
		return false
	}
	for _, r := range s {
		if !unicode.IsPrint(r) {
			return false
		}
	}
	return true
}
func (r Room) Valid() bool {
	return Hex(r.ID, 32) && Hex(r.Pin, 64) && r.Name != "" && Text(r.Name, 80) && r.Map != "" && Text(r.Map, 240) && Text(r.Mods, 160) && r.Protocol > 0 && r.Protocol < 65536 && r.Players >= 1 && r.Players <= 4
}

type Message struct {
	Op                                string
	Room                              *Room  `json:",omitempty"`
	Rooms                             []Room `json:",omitempty"`
	ID, Owner, Ticket, IP, Error, SDP string `json:",omitempty"`
	Players                           int    `json:",omitempty"`
}

func Write(w io.Writer, m Message) error {
	data, err := json.Marshal(m)
	if err != nil {
		return err
	}
	if len(data) > MaxFrame {
		return errors.New("directory message too large")
	}
	packet := binary.BigEndian.AppendUint32(nil, uint32(len(data)))
	_, err = w.Write(append(packet, data...))
	return err
}
func Read(r io.Reader) (m Message, err error) {
	var size [4]byte
	if _, err = io.ReadFull(r, size[:]); err != nil {
		return
	}
	n := binary.BigEndian.Uint32(size[:])
	if n == 0 || n > MaxFrame {
		return m, errors.New("invalid directory frame")
	}
	b := make([]byte, n)
	if _, err = io.ReadFull(r, b); err != nil {
		return
	}
	if err = json.Unmarshal(b, &m); err != nil {
		return
	}
	if m.Error != "" {
		if !Text(m.Error, 160) {
			return m, errors.New("directory request denied")
		}
		err = errors.New(m.Error)
	}
	return
}

// Community deployments supply their own CA file or use the system trust store.
type Endpoint struct{ Address, CA, STUN, Connect string }

func (e Endpoint) Dial(m Message) (net.Conn, error) {
	cfg := &tls.Config{MinVersion: tls.VersionTLS13, NextProtos: []string{Version}}
	if e.CA != "" || e.Address == Default || e.Address == Address {
		data := official
		if e.CA != "" {
			var err error
			data, err = os.ReadFile(e.CA)
			if err != nil {
				return nil, err
			}
		}
		cfg.RootCAs = x509.NewCertPool()
		if !cfg.RootCAs.AppendCertsFromPEM(data) {
			return nil, errors.New("invalid directory certificate")
		}
	}
	destination := e.Address
	if e.Connect != "" {
		destination = e.Connect
		name, _, err := net.SplitHostPort(e.Address)
		if err != nil {
			return nil, err
		}
		cfg.ServerName = name
	}
	c, err := tls.DialWithDialer(&net.Dialer{Timeout: 5 * time.Second}, "tcp", destination, cfg)
	if err != nil {
		return nil, fmt.Errorf("directory %s: %w", e.Address, err)
	}
	if c.ConnectionState().NegotiatedProtocol != Version {
		c.Close()
		return nil, errors.New("incompatible directory")
	}
	c.SetDeadline(time.Now().Add(10 * time.Second))
	if err = Write(c, m); err != nil {
		c.Close()
		return nil, err
	}
	return c, nil
}
func (e Endpoint) Request(m Message) (Message, error) {
	c, err := e.Dial(m)
	if err != nil {
		return Message{}, err
	}
	defer c.Close()
	return Read(c)
}
