package main

import (
	"bufio"
	"context"
	"errors"
	"fmt"
	"net"
	"os"
	"sync"
	"time"

	"openemery.org/online/internal/link"
	"openemery.org/online/internal/wire"
)

// Junk joins must not hold every slot, and passwords must not be guessed
// freely. The helper sees only bytes, so a connection that ends before the
// game's handshake and lobby deadlines have passed counts as a failure.
const (
	guestSettled  = 30 * time.Second
	guestPending  = 2 // unsettled connections per source; leaves a slot for others
	guestFailures = 8
	guestLockout  = 5 * time.Minute
	guestTracked  = 1024
)

type gate struct {
	sync.Mutex
	guests map[string]*guestRecord
}
type guestRecord struct {
	pending, failures int
	last, blocked     time.Time
}

func (g *gate) admit(source string, now time.Time) bool {
	g.Lock()
	defer g.Unlock()
	if g.guests == nil {
		g.guests = make(map[string]*guestRecord)
	}
	r := g.guests[source]
	if r == nil {
		if len(g.guests) >= guestTracked {
			for key, old := range g.guests {
				if old.pending == 0 && now.After(old.blocked) {
					delete(g.guests, key)
				}
			}
		}
		if len(g.guests) >= guestTracked {
			// Still full (e.g. many active lockouts): evict the oldest idle entry, or deny if all are pending.
			var oldestKey string
			var oldestLast time.Time
			for key, old := range g.guests {
				if old.pending == 0 && (oldestKey == "" || old.last.Before(oldestLast)) {
					oldestKey = key
					oldestLast = old.last
				}
			}
			if oldestKey == "" {
				return false
			}
			delete(g.guests, oldestKey)
		}
		r = &guestRecord{}
		g.guests[source] = r
	}
	if now.Before(r.blocked) || r.pending >= guestPending {
		return false
	}
	if now.Sub(r.last) > guestLockout {
		r.failures = 0
	}
	r.pending++
	r.last = now
	return true
}

// Called once for every admitted connection.
func (g *gate) done(source string, settled bool, now time.Time) {
	g.Lock()
	defer g.Unlock()
	r := g.guests[source]
	if r == nil {
		return
	}
	r.pending--
	r.last = now
	if settled {
		r.failures = 0
	} else if r.failures++; r.failures >= guestFailures {
		r.failures = 0
		r.blocked = now.Add(guestLockout)
	}
}

type host struct {
	l       *launcher
	local   string
	slots   chan struct{}
	rotate  chan struct{}
	started chan struct{}
	gate    gate
}

func newHost(l *launcher, local string) *host {
	return &host{l: l, local: local, slots: make(chan struct{}, 3), rotate: make(chan struct{}, 1), started: make(chan struct{}, 1)}
}

var errStarted = errors.New("lobby started")

func (h *host) commands() {
	scan := bufio.NewScanner(os.Stdin)
	for scan.Scan() {
		if scan.Text() == "rotate" {
			select {
			case h.rotate <- struct{}{}:
			default:
			}
		}
	}
}

func (h *host) publish(ctx context.Context, owner string) {
	info := h.l.room
	for ctx.Err() == nil {
		info.ID = wire.ID(owner)
		info.Players = 1 + len(h.slots)
		err := h.register(ctx, owner, info)
		if errors.Is(err, errStarted) {
			// Re-register the same capability unlisted. Established links are
			// independent of registration, and returning players keep their code.
			info.Private = true
			continue
		}
		if err == nil {
			owner = wire.Token()
			continue
		}
		if h.l.menu {
			fmt.Println("offline")
		} else {
			fmt.Fprintln(os.Stderr, "Directory disconnected, retrying in 5s:", err)
		}
		select {
		case <-ctx.Done():
			return
		case <-time.After(5 * time.Second):
		}
	}
}
func (h *host) register(ctx context.Context, owner string, info wire.Room) error {
	c, err := h.l.endpoint.Dial(wire.Message{Op: "host", Owner: owner, Room: &info})
	if err != nil {
		return err
	}
	defer c.Close()
	m, err := wire.Read(c)
	if err != nil {
		return err
	}
	if m.Op != "registered" {
		return fmt.Errorf("registration refused")
	}
	if h.l.menu {
		fmt.Println("registered\t" + info.ID)
	} else if info.Private && !h.l.room.Private {
		fmt.Println("Game started. Public listing closed, room ID retained for reconnects.")
	} else if info.Private {
		fmt.Println("Private join code:", info.ID, "(type rotate to replace)")
	} else {
		fmt.Println("Public room:", info.ID)
	}
	c.SetDeadline(time.Time{})
	done := make(chan error, 1)
	go func() {
		for {
			c.SetReadDeadline(time.Now().Add(40 * time.Second))
			invite, err := wire.Read(c)
			if err != nil {
				done <- err
				return
			}
			if invite.Op != "invite" || !wire.Hex(invite.Ticket, 48) || net.ParseIP(invite.IP) == nil {
				continue
			}
			select {
			case h.slots <- struct{}{}:
				if h.gate.admit(wire.Source(invite.IP), time.Now()) {
					go h.accept(invite)
				} else {
					<-h.slots
				}
			default:
			}
		}
	}()
	ticker := time.NewTicker(2 * time.Second)
	defer ticker.Stop()
	last := time.Now()
	for {
		select {
		case <-ctx.Done():
			return ctx.Err()
		case <-h.started:
			if !info.Private {
				return errStarted
			}
		case <-h.rotate:
			return nil
		case err := <-done:
			return err
		case <-ticker.C:
			players := 1 + len(h.slots)
			if info.Players == players && time.Since(last) < 14*time.Second {
				continue
			}
			info.Players = players
			last = time.Now()
			c.SetWriteDeadline(last.Add(5 * time.Second))
			if err := wire.Write(c, wire.Message{Op: "alive", Players: players}); err != nil {
				return err
			}
		}
	}
}
func (h *host) accept(invite wire.Message) {
	source := wire.Source(invite.IP)
	settled := time.AfterFunc(guestSettled, func() { h.gate.done(source, true, time.Now()) })
	defer func() {
		if settled.Stop() {
			h.gate.done(source, false, time.Now())
		}
		<-h.slots
	}()
	route, err := h.l.pair(wire.Message{Op: "accept", Ticket: invite.Ticket}, false)
	if err != nil {
		fmt.Fprintln(os.Stderr, "Introduction failed:", err)
		return
	}
	local, err := net.DialTimeout("tcp4", h.local, 2*time.Second)
	if err != nil {
		route.Close()
		return
	}
	ip := net.ParseIP(invite.IP).String()
	if _, err = fmt.Fprintf(local, "%s%-45s", h.l.key, ip); err != nil {
		route.Close()
		local.Close()
		return
	}
	if h.l.menu {
		fmt.Println("route\t" + route.String())
	} else {
		fmt.Printf("Guest %s via %s\n", ip, route)
	}
	link.Bridge(local, route)
}
