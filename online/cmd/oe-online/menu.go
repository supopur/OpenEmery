package main

// The in-game menu starts the helper with private pipes, never a shell.
// One request per process. Passwords and game data remain in the game.
// All variable text is printable UTF-8 so tabs and newlines are unambiguous.
import (
	"bufio"
	"context"
	"errors"
	"fmt"
	"net"
	"os"
	"strconv"
	"strings"

	"openemery.org/online/internal/wire"
)

func menu() error {
	in := bufio.NewScanner(os.Stdin)
	if !in.Scan() {
		if err := in.Err(); err != nil {
			return err
		}
		return errors.New("unexpected EOF")
	}
	fields := strings.Split(in.Text(), "\t")
	l := launcher{key: wire.Token(), menu: true, endpoint: wire.Endpoint{Address: wire.Default, STUN: "auto"}}
	if address := os.Getenv("OE_DIRECTORY"); address != "" {
		l.endpoint.Address = address
		l.endpoint.CA = os.Getenv("OE_DIRECTORY_CA")
		if stun := os.Getenv("OE_STUN"); stun != "" {
			l.endpoint.STUN = stun
		}
	}
	if err := l.configure(); err != nil {
		return err
	}
	invalid := errors.New("invalid menu request")
	switch fields[0] {
	case "list":
		if len(fields) != 1 {
			return invalid
		}
		if err := browse(l.endpoint, func(r wire.Room) {
			fmt.Printf("room\t%s\t%s\t%s\t%s\t%d\t%d\t%t\t%s\n", r.ID, r.Name, r.Map, r.Mods, r.Protocol, r.Players, r.Locked, r.Pin)
		}, func() {}); err != nil {
			return err
		}
		fmt.Println("done")
		return nil
	case "join":
		if len(fields) != 4 || !wire.Hex(fields[1], 32) {
			return errors.New("enter a 32-character join code")
		}
		if fields[3] != "relay" && fields[3] != "auto" {
			return invalid
		}
		if err := l.lookup(fields[1], fields[2]); err != nil {
			return err
		}
		l.force = fields[3] == "relay"
		ln, err := net.Listen("tcp4", "127.0.0.1:0")
		if err != nil {
			return err
		}
		defer ln.Close()
		l.serveGuest(ln)
		fmt.Printf("join\t%s\t%s\t%s\t%s\t%d\t%t\n", l.key, ln.Addr(), l.room.Pin, l.room.Map, l.room.Protocol, l.room.Locked)
	case "host":
		if len(fields) != 6 || (fields[1] != "auto" && fields[1] != "relay") ||
			(fields[2] != "private" && fields[2] != "public") || (fields[3] != "open" && fields[3] != "locked") {
			return invalid
		}
		l.force = fields[1] == "relay"
		l.room.Private = fields[2] == "private"
		l.room.Locked = fields[3] == "locked"
		l.room.Name, l.room.Mods = fields[4], fields[5]
		if !wire.Text(l.room.Name, 80) || l.room.Name == "" || !wire.Text(l.room.Mods, 160) {
			return errors.New("invalid server or mod name")
		}
		fmt.Println("host\t" + l.key)
		if !in.Scan() {
			return in.Err()
		}
		ready := strings.Split(in.Text(), "\t")
		if len(ready) != 5 || ready[0] != "publish" {
			return invalid
		}
		port, err := strconv.ParseUint(ready[1], 10, 16)
		if err != nil || port == 0 {
			return invalid
		}
		owner := wire.Token()
		l.room.ID = wire.ID(owner)
		l.room.Players = 1
		l.room.Pin = ready[2]
		l.room.Protocol, _ = strconv.Atoi(ready[3])
		l.room.Map = ready[4]
		if !l.room.Valid() {
			return errors.New("invalid map or host details")
		}
		h := newHost(&l, net.JoinHostPort("127.0.0.1", ready[1]))
		ctx, cancel := context.WithCancel(context.Background())
		defer cancel()
		go h.publish(ctx, owner)
		if !in.Scan() {
			return in.Err()
		}
		if in.Text() != "started" {
			return invalid
		}
		h.started <- struct{}{}
	default:
		return invalid
	}
	// A closed parent or a stopped game releases every registration and route.
	in.Scan()
	return in.Err()
}
