// Package lobby manages an in-memory room directory and a bounded rendezvous
// relay. The service never dials an address supplied by a player.
package lobby

import (
	"context"
	"crypto/tls"
	"net"
	"sort"
	"sync"
	"time"

	"golang.org/x/time/rate"
	"openemery.org/online/internal/wire"
)

// Shares of the service's limits one source may use at once. A few players
// behind one NAT must still fit.
const (
	sourceClients = 24
	sourceRooms   = 4
	sourcePairs   = 6
)

type room struct {
	source  string
	listing wire.Room
	notify  chan wire.Message
	joins   *rate.Limiter
}
type ticket struct {
	host *room
	peer chan net.Conn
	done chan struct{}
}
type Server struct {
	mu                    sync.Mutex
	rooms                 map[string]*room
	pending               map[string]*ticket
	clients               chan struct{}
	pairs                 chan struct{}
	connections, attempts sources
	bandwidth             *rate.Limiter
	budget                budget
	held, relaying        shares
	relayed               allowance
}

func New(state string, daily int64) *Server {
	return &Server{
		rooms: make(map[string]*room), pending: make(map[string]*ticket),
		clients: make(chan struct{}, 256), pairs: make(chan struct{}, 48),
		bandwidth: rate.NewLimiter(6<<20, 1<<20), budget: budget{path: state, limit: daily},
		// An eighth of the day per source, but never so little that one match cannot fit.
		relayed: allowance{limit: min(daily, max(daily/8, 256<<20))},
	}
}

func (s *Server) Serve(l net.Listener) error {
	for {
		c, err := l.Accept()
		if err != nil {
			return err
		}
		source := wire.Source(remoteIP(c))
		if !s.connections.allow(source, 6, 48) || !s.held.take(source, sourceClients) {
			c.Close()
			continue
		}
		select {
		case s.clients <- struct{}{}:
			go func() { defer func() { s.held.release(source); <-s.clients }(); s.handle(c) }()
		default:
			s.held.release(source)
			c.Close()
		}
	}
}
func deny(c net.Conn, why string) { wire.Write(c, wire.Message{Op: "error", Error: why}) }

func (s *Server) handle(c net.Conn) {
	handedOff := false
	defer func() {
		if !handedOff {
			c.Close()
		}
	}()
	c.SetDeadline(time.Now().Add(6 * time.Second))
	tc, ok := c.(*tls.Conn)
	if !ok || tc.Handshake() != nil || tc.ConnectionState().NegotiatedProtocol != wire.Version {
		return
	}
	m, err := wire.Read(c)
	if err != nil {
		return
	}
	switch m.Op {
	case "list":
		s.mu.Lock()
		var page []wire.Room
		for _, r := range s.rooms {
			if !r.listing.Private && r.listing.ID > m.ID {
				page = append(page, r.listing)
			}
		}
		s.mu.Unlock()
		sort.Slice(page, func(i, j int) bool { return page[i].ID < page[j].ID })
		next := ""
		if len(page) > 16 {
			page = page[:16]
			next = page[15].ID
		}
		wire.Write(c, wire.Message{Op: "rooms", Rooms: page, ID: next})
	case "host":
		s.host(c, m)
	case "lookup", "join":
		if !s.attempts.allow(wire.Source(remoteIP(c)), 1, 12) {
			deny(c, "too many attempts, try again shortly")
			return
		}
		s.mu.Lock()
		r := s.rooms[m.ID]
		var info wire.Room
		if r != nil {
			info = r.listing
		}
		s.mu.Unlock()
		if r == nil {
			deny(c, "room unavailable")
			return
		}
		if m.Op == "lookup" {
			wire.Write(c, wire.Message{Op: "room", Room: &info})
			return
		}
		if info.Players >= 4 {
			deny(c, "room full")
			return
		}
		if !r.joins.Allow() {
			deny(c, "room busy")
			return
		}
		s.join(c, r)
	case "accept":
		s.mu.Lock()
		t := s.pending[m.Ticket]
		if t != nil && s.rooms[t.host.listing.ID] == t.host {
			delete(s.pending, m.Ticket)
		} else {
			t = nil
		}
		s.mu.Unlock()
		if t == nil {
			deny(c, "expired introduction")
			return
		}
		select {
		case t.peer <- c:
			handedOff = true
		case <-t.done:
		}
	default:
		deny(c, "unsupported request")
	}
}

func (s *Server) host(c net.Conn, m wire.Message) {
	if m.Room == nil || !m.Room.Valid() || !wire.Hex(m.Owner, 48) || wire.ID(m.Owner) != m.Room.ID {
		deny(c, "invalid listing")
		return
	}
	r := &room{source: wire.Source(remoteIP(c)), listing: *m.Room, notify: make(chan wire.Message, 4), joins: rate.NewLimiter(2, 8)}
	id := r.listing.ID
	s.mu.Lock()
	owned := 0
	for _, other := range s.rooms {
		if other.source == r.source {
			owned++
		}
	}
	if len(s.rooms) >= 128 || owned >= sourceRooms || s.rooms[id] != nil {
		s.mu.Unlock()
		deny(c, "listing unavailable")
		return
	}
	s.rooms[id] = r
	s.mu.Unlock()
	defer func() {
		s.mu.Lock()
		delete(s.rooms, id)
		s.mu.Unlock()
	}()
	if wire.Write(c, wire.Message{Op: "registered"}) != nil {
		return
	}
	closed := make(chan struct{})
	go func() {
		defer close(closed)
		heartbeats := rate.NewLimiter(2, 8)
		for {
			c.SetReadDeadline(time.Now().Add(45 * time.Second))
			update, err := wire.Read(c)
			if err != nil || update.Op != "alive" || update.Players < 1 || update.Players > 4 || !heartbeats.Allow() {
				return
			}
			s.mu.Lock()
			r.listing.Players = update.Players
			s.mu.Unlock()
		}
	}()
	ticker := time.NewTicker(15 * time.Second)
	defer ticker.Stop()
	for {
		var msg wire.Message
		select {
		case <-closed:
			return
		case msg = <-r.notify:
		case <-ticker.C:
			msg.Op = "ping"
		}
		c.SetWriteDeadline(time.Now().Add(5 * time.Second))
		if wire.Write(c, msg) != nil {
			return
		}
	}
}

func (s *Server) join(guest net.Conn, r *room) {
	source := wire.Source(remoteIP(guest))
	if !s.relaying.take(source, sourcePairs) {
		deny(guest, "too many connections from your address")
		return
	}
	defer s.relaying.release(source)
	select {
	case s.pairs <- struct{}{}:
		defer func() { <-s.pairs }()
	default:
		deny(guest, "relay at capacity")
		return
	}
	key := wire.Token()
	t := &ticket{host: r, peer: make(chan net.Conn), done: make(chan struct{})}
	s.mu.Lock()
	s.pending[key] = t
	s.mu.Unlock()
	defer func() { close(t.done); s.mu.Lock(); delete(s.pending, key); s.mu.Unlock() }()
	select {
	case r.notify <- wire.Message{Op: "invite", IP: remoteIP(guest), Ticket: key}:
	default:
		deny(guest, "host busy")
		return
	}
	select {
	case host := <-t.peer:
		defer host.Close()
		ready := wire.Message{Op: "paired"}
		if wire.Write(host, ready) != nil || wire.Write(guest, ready) != nil {
			return
		}
		// Only the two authenticated directory sockets are ever connected.
		// They exchange offers, then close for direct play or carry peer TLS.
		ctx, cancel := context.WithCancel(context.Background())
		defer cancel()
		done := make(chan struct{}, 2)
		pump := func(dst, src net.Conn) {
			defer func() { done <- struct{}{} }()
			limiter := rate.NewLimiter(1<<20, 256<<10)
			buf := make([]byte, 16<<10)
			for {
				src.SetReadDeadline(time.Now().Add(45 * time.Second))
				n, err := src.Read(buf)
				if n > 0 {
					if limiter.WaitN(ctx, n) != nil || s.bandwidth.WaitN(ctx, n) != nil ||
						!s.relayed.take(source, int64(n)) || !s.budget.take(int64(n)) {
						return
					}
					dst.SetWriteDeadline(time.Now().Add(15 * time.Second))
					if _, e := dst.Write(buf[:n]); e != nil {
						return
					}
				}
				if err != nil {
					return
				}
			}
		}
		go pump(host, guest)
		go pump(guest, host)
		<-done
		cancel()
		host.Close()
		guest.Close()
		<-done
	case <-time.After(4 * time.Second):
		deny(guest, "host unavailable or full")
	}
}
