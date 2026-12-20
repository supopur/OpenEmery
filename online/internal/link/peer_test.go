package link

import (
	"bytes"
	"io"
	"net"
	"openemery.org/online/internal/wire"
	"strings"
	"testing"
	"time"
)

// Remove all candidate addresses from both descriptions. This simulates
// a pair that cannot reach each other without requiring firewall changes.
type noCandidates struct {
	net.Conn
	first bool
}

func (c *noCandidates) Write(p []byte) (int, error) {
	if !c.first {
		return c.Conn.Write(p)
	}
	c.first = false
	m, err := wire.Read(bytes.NewReader(p))
	if err != nil {
		return 0, err
	}
	var lines []string
	for _, line := range strings.Split(m.SDP, "\r\n") {
		if !strings.HasPrefix(line, "a=candidate:") {
			lines = append(lines, line)
		}
	}
	m.SDP = strings.Join(lines, "\r\n")
	if err := wire.Write(c.Conn, m); err != nil {
		return 0, err
	}
	return len(p), nil
}

func TestRoutes(t *testing.T) {
	for _, mode := range []string{"direct", "guest relay", "host relay", "no ICE path"} {
		t.Run(mode, func(t *testing.T) {
			a, b := net.Pipe()
			if mode == "no ICE path" {
				a = &noCandidates{a, true}
				b = &noCandidates{b, true}
			}
			defer a.Close()
			defer b.Close()
			host := make(chan *Route, 1)
			go func() {
				r, err := Negotiate(a, false, mode == "host relay", "")
				if err != nil {
					t.Error(err)
				}
				host <- r
			}()
			guest, err := Negotiate(b, true, mode == "guest relay", "")
			if err != nil {
				t.Fatal(err)
			}
			defer guest.Close()
			r := <-host
			if r == nil {
				t.Fatal("no host route")
			}
			defer r.Close()
			if guest.Direct != r.Direct || r.Direct != (mode == "direct") {
				t.Fatal("unexpected route", guest, r)
			}
			x, y := net.Pipe()
			defer x.Close()
			u, v := net.Pipe()
			defer u.Close()
			go Bridge(y, guest)
			go Bridge(v, r)
			x.SetDeadline(time.Now().Add(6 * time.Second))
			u.SetDeadline(time.Now().Add(6 * time.Second))
			data := bytes.Repeat([]byte("test data"), 90000)
			go x.Write(data)
			got := make([]byte, len(data))
			if _, err := io.ReadFull(u, got); err != nil || !bytes.Equal(got, data) {
				t.Fatal("stream mismatch", err)
			}
		})
	}
}
