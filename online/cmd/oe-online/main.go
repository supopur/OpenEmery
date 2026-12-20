// oe-online launches the existing viewer and handles internet connectivity.
// It never loads game files, interprets game messages or runs a simulation.
package main

import (
	"bufio"
	"context"
	"crypto/subtle"
	"errors"
	"flag"
	"fmt"
	"io"
	"net"
	"os"
	"os/exec"
	"path/filepath"
	"runtime"
	"strconv"
	"strings"
	"time"

	"golang.org/x/term"
	"openemery.org/online/internal/link"
	"openemery.org/online/internal/wire"
)

type launcher struct {
	endpoint      wire.Endpoint
	room          wire.Room
	key, password string
	force         bool
	args          []string
	menu          bool
}

func main() {
	if len(os.Args) == 2 && os.Args[1] == "menu" {
		if err := menu(); err != nil {
			message := err.Error()
			if !wire.Text(message, 512) {
				message = "Internet connection failed"
			}
			fmt.Println("error\t" + message)
			os.Exit(1)
		}
		return
	}
	if err := run(); err != nil {
		fmt.Fprintln(os.Stderr, "oe-online:", err)
		os.Exit(1)
	}
}
func secret(prompt, env string) (string, error) {
	if value := os.Getenv(env); value != "" {
		return value, nil
	}
	if !term.IsTerminal(int(os.Stdin.Fd())) {
		return "", fmt.Errorf("set %s or run in a terminal", env)
	}
	fmt.Fprint(os.Stderr, prompt)
	b, err := term.ReadPassword(int(os.Stdin.Fd()))
	fmt.Fprintln(os.Stderr)
	if err != nil {
		return "", err
	}
	if len(b) == 0 || len(b) > 128 {
		return "", errors.New("expected 1 to 128 bytes")
	}
	return string(b), nil
}
func viewerPath() (string, error) {
	path, err := os.Executable()
	if err != nil {
		return "", err
	}
	name := "oe-viewer"
	if runtime.GOOS == "windows" {
		name += ".exe"
	}
	return filepath.Join(filepath.Dir(path), name), nil
}

func localProtocol() (int, error) {
	path, err := viewerPath()
	if err != nil {
		return 0, err
	}
	version, err := exec.Command(path, "--protocol-version").Output()
	if err != nil {
		return 0, errors.New("could not read protocol from oe-viewer alongside oe-online")
	}
	return strconv.Atoi(strings.TrimSpace(string(version)))
}

func run() error {
	if len(os.Args) < 2 {
		return errors.New("use host, list or join. For help use oe-online host --help")
	}
	mode := os.Args[1]
	opts := flag.NewFlagSet(mode, flag.ExitOnError)
	l := launcher{key: wire.Token()}
	opts.StringVar(&l.endpoint.Address, "directory", wire.Default, "directory host:port")
	opts.StringVar(&l.endpoint.CA, "ca", "", "community directory PEM trust file")
	opts.StringVar(&l.endpoint.Connect, "connect", "", "override TCP destination (keep directory TLS identity)")
	if mode != "list" {
		opts.StringVar(&l.endpoint.STUN, "stun", "auto", "STUN host:port, auto uses directory host:3478, empty disables")
		opts.BoolVar(&l.force, "relay", false, "skip direct connection attempts")
	}
	var id, pin string
	switch mode {
	case "host":
		opts.BoolVar(&l.room.Private, "private", false, "hide from public list and require invitation code")
		opts.BoolVar(&l.room.Locked, "locked", false, "prompt for a room password")
		opts.StringVar(&l.room.Name, "name", "OpenEmery", "room name")
		opts.StringVar(&l.room.Mods, "mods", "Base game", "displayed mod names and versions")
	case "join":
		opts.StringVar(&id, "room", "", "public room ID (omit for a private code prompt)")
		opts.StringVar(&pin, "pin", "", "also require this host certificate fingerprint")
	case "list":
	default:
		return errors.New("expected host, list or join")
	}
	opts.Parse(os.Args[2:])
	if err := l.configure(); err != nil {
		return err
	}
	var err error
	if mode == "list" {
		protocol, err := localProtocol()
		if err != nil {
			return err
		}
		return list(l.endpoint, protocol)
	}
	l.args = opts.Args()
	if len(l.args) < 2 {
		return errors.New("append -- [viewer options] <game dir> [mods...] <map>")
	}
	for _, arg := range l.args {
		switch arg {
		case "--lan-host", "--lan-list", "--join", "--online-bridge", "--port", "--no-discovery", "--pin":
			return fmt.Errorf("launcher controls %s", arg)
		}
	}
	if mode == "join" {
		if id == "" {
			id, err = secret("Join code: ", "OE_JOIN_CODE")
			if err != nil {
				return err
			}
		}
		if !wire.Hex(id, 32) {
			return errors.New("invalid room ID or join code")
		}
		if err := l.lookup(id, pin); err != nil {
			return err
		}
		protocol, err := localProtocol()
		if err != nil {
			return err
		}
		if l.room.Protocol != protocol {
			return fmt.Errorf("incompatible game protocol %d, viewer uses %d", l.room.Protocol, protocol)
		}
		fmt.Printf("Joining %s on %s, host fingerprint %s\n", l.room.Name, l.room.Map, l.room.Pin)
	} else if l.room.Name == "" || !wire.Text(l.room.Name, 80) || !wire.Text(l.room.Mods, 160) {
		return errors.New("invalid room name or mods label")
	}
	if l.room.Locked {
		l.password, err = secret("Room password: ", "OE_ROOM_PASSWORD")
		if err != nil {
			return err
		}
		if len(l.password) > 128 {
			return errors.New("room password too long")
		}
	}
	if !l.force {
		fmt.Fprintln(os.Stderr, "Direct connections share network addresses with the other player. Use --relay to skip ICE.")
	}
	if mode == "host" {
		return l.host()
	}
	return l.join()
}

func list(e wire.Endpoint, protocol int) error {
	return browse(e, func(r wire.Room) {
		status := "open"
		if r.Locked {
			status = "locked"
		}
		if r.Protocol != protocol {
			status += " incompatible"
		}
		if r.Players == 4 {
			status += " full"
		}
		fmt.Printf("%s  %d/4  %s  %s  %s  %s  protocol %d\n", r.ID, r.Players, status, r.Name, r.Map, r.Mods, r.Protocol)
	}, func() { fmt.Println("No public games.") })
}
func browse(e wire.Endpoint, show func(wire.Room), empty func()) error {
	cursor := ""
	for page := 0; page < 8; page++ {
		m, err := e.Request(wire.Message{Op: "list", ID: cursor})
		if err != nil {
			return err
		}
		if m.Op != "rooms" {
			return errors.New("invalid list response")
		}
		for _, r := range m.Rooms {
			if !r.Valid() || r.Private {
				return errors.New("invalid public listing")
			}
			show(r)
		}
		if page == 0 && len(m.Rooms) == 0 {
			empty()
		}
		if m.ID == "" {
			break
		}
		cursor = m.ID
	}
	return nil
}

// Start only the viewer beside this executable. Pass ephemeral secrets via
// the inherited environment. An invitation code is never needed by the viewer.
func (l *launcher) viewer(ctx context.Context, args ...string) (*exec.Cmd, error) {
	path, err := viewerPath()
	if err != nil {
		return nil, err
	}
	args = append(args, "--online-bridge")
	cmd := exec.CommandContext(ctx, path, append(args, l.args...)...)
	cmd.Env = append(os.Environ(), "OE_BRIDGE_KEY="+l.key, "OE_ROOM_PASSWORD="+l.password, "OE_JOIN_CODE=")
	cmd.Stderr = os.Stderr
	return cmd, nil
}

func (l *launcher) join() error {
	ln, err := net.Listen("tcp4", "127.0.0.1:0")
	if err != nil {
		return err
	}
	defer ln.Close()
	cmd, err := l.viewer(context.Background(), "--join", ln.Addr().String(), "--pin", l.room.Pin)
	if err != nil {
		return err
	}
	cmd.Stdout = os.Stdout
	l.serveGuest(ln)
	return cmd.Run()
}

func (l *launcher) pair(m wire.Message, guest bool) (*link.Route, error) {
	c, err := l.endpoint.Dial(m)
	if err != nil {
		return nil, err
	}
	reply, err := wire.Read(c)
	if err != nil {
		c.Close()
		return nil, err
	}
	if reply.Op != "paired" {
		c.Close()
		return nil, errors.New("directory refused introduction")
	}
	return link.Negotiate(c, guest, l.force, l.endpoint.STUN)
}

func (l *launcher) host() error {
	ctx, cancel := context.WithCancel(context.Background())
	defer cancel()
	cmd, err := l.viewer(ctx, "--lan-host", "--no-discovery")
	if err != nil {
		return err
	}
	out, err := cmd.StdoutPipe()
	if err != nil {
		return err
	}
	if err = cmd.Start(); err != nil {
		return err
	}
	reader := bufio.NewReader(out)
	for {
		line, err := reader.ReadString('\n')
		if err != nil {
			if exit := cmd.Wait(); exit != nil {
				return exit
			}
			return errors.New("viewer exited before hosting")
		}
		if !strings.HasPrefix(line, "OE-READY ") {
			fmt.Print(line)
			continue
		}
		parts := strings.SplitN(strings.TrimRight(line, "\r\n"), " ", 5)
		if len(parts) != 5 {
			break
		}
		port, err := strconv.ParseUint(parts[1], 10, 16)
		if err != nil || port == 0 {
			break
		}
		l.room.Pin = parts[2]
		l.room.Protocol, _ = strconv.Atoi(parts[3])
		l.room.Map = parts[4]
		l.room.Players = 1
		owner := wire.Token()
		l.room.ID = wire.ID(owner)
		if !l.room.Valid() {
			break
		}
		h := newHost(l, "127.0.0.1:"+parts[1])
		if l.room.Private {
			go h.commands()
		}
		go h.publish(ctx, owner)
		for {
			line, err := reader.ReadString('\n')
			if strings.TrimRight(line, "\r\n") == "OE-STARTED" {
				h.started <- struct{}{}
				io.Copy(os.Stdout, reader)
				break
			}
			fmt.Print(line)
			if err != nil {
				break
			}
		}
		return cmd.Wait()
	}
	cancel()
	cmd.Wait()
	return errors.New("invalid viewer startup metadata")
}

func (l *launcher) configure() error {
	host, _, err := net.SplitHostPort(l.endpoint.Address)
	if err != nil {
		return err
	}
	// Negative DNS cache entries can outlive a new record. Only the built-in
	// deployment has a known alternate address and a dedicated trust anchor.
	if l.endpoint.Address == wire.Default && l.endpoint.Connect == "" && l.endpoint.CA == "" {
		if _, err := net.LookupHost(host); err != nil {
			l.endpoint.Connect = wire.Address
			host, _, _ = net.SplitHostPort(wire.Address)
		}
	}
	if l.endpoint.STUN == "auto" {
		l.endpoint.STUN = net.JoinHostPort(host, "3478")
	}
	return nil
}

func (l *launcher) lookup(id, pin string) error {
	reply, err := l.endpoint.Request(wire.Message{Op: "lookup", ID: id})
	if err != nil {
		return err
	}
	if reply.Room == nil || !reply.Room.Valid() || reply.Room.ID != id {
		return errors.New("invalid room")
	}
	l.room = *reply.Room
	if pin != "" && l.room.Pin != pin {
		return errors.New("host fingerprint mismatch")
	}
	if l.room.Players >= 4 {
		return errors.New("room full")
	}
	return nil
}

func (l *launcher) serveGuest(ln net.Listener) {
	go func() {
		for {
			c, err := ln.Accept()
			if err != nil {
				return
			}
			c.SetReadDeadline(time.Now().Add(2 * time.Second))
			key := make([]byte, len(l.key))
			if _, err = io.ReadFull(c, key); err != nil || subtle.ConstantTimeCompare(key, []byte(l.key)) != 1 {
				c.Close()
				continue
			}
			c.SetReadDeadline(time.Time{})
			go func() {
				defer c.Close()
				route, err := l.pair(wire.Message{Op: "join", ID: l.room.ID}, true)
				if err != nil {
					fmt.Fprintln(os.Stderr, "Join failed:", err)
					return
				}
				if l.menu {
					fmt.Println("route\t" + route.String())
				} else {
					fmt.Println("Guest route:", route)
				}
				link.Bridge(c, route)
			}()
		}
	}()
}
