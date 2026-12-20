package main

import (
	"bufio"
	"context"
	"fmt"
	"io"
	"net"
	"os"
	"os/exec"
	"strings"
	"testing"
	"time"

	"openemery.org/online/internal/lobby"
	"openemery.org/online/internal/testdir"
)

// Run the actual stdio protocol in a subprocess so the test also covers
// independent room lifetimes, EOF and flushing intermediate responses.
func TestMenuProcess(t *testing.T) {
	if os.Getenv("OE_TEST_MENU") != "1" {
		return
	}
	os.Args = []string{"oe-online", "menu"}
	main()
	os.Exit(0)
}

type helper struct {
	in  io.WriteCloser
	out *bufio.Scanner
}

func start(t *testing.T, line string) helper {
	t.Helper()
	ctx, cancel := context.WithTimeout(t.Context(), 20*time.Second)
	t.Cleanup(cancel)
	cmd := exec.CommandContext(ctx, os.Args[0], "-test.run=^TestMenuProcess$")
	cmd.Env = append(os.Environ(), "OE_TEST_MENU=1")
	cmd.Stderr = os.Stderr
	in, err := cmd.StdinPipe()
	if err != nil {
		t.Fatal(err)
	}
	out, err := cmd.StdoutPipe()
	if err != nil {
		t.Fatal(err)
	}
	if err = cmd.Start(); err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { in.Close(); cmd.Wait() })
	fmt.Fprintln(in, line)
	return helper{in, bufio.NewScanner(out)}
}
func (h helper) expect(t *testing.T, op string, n int) []string {
	t.Helper()
	if !h.out.Scan() {
		t.Fatalf("no %s response: %v", op, h.out.Err())
	}
	f := strings.Split(h.out.Text(), "\t")
	if len(f) != n || f[0] != op {
		t.Fatalf("expected %s, got %q", op, f[0])
	}
	return f
}
func TestMenuRoom(t *testing.T) {
	listener, e := testdir.Listen(t)
	go lobby.New("", 1<<24).Serve(listener)
	t.Setenv("OE_DIRECTORY", e.Address)
	t.Setenv("OE_DIRECTORY_CA", e.CA)
	local, err := net.ListenTCP("tcp4", &net.TCPAddr{IP: net.IPv4(127, 0, 0, 1)})
	if err != nil {
		t.Fatal(err)
	}
	defer local.Close()
	pin := strings.Repeat("a", 64)
	host := start(t, "host\tauto\tpublic\tlocked\tŠtáb\tMod v1")
	secret := host.expect(t, "host", 2)[1]
	fmt.Fprintf(host.in, "publish\t%d\t%s\t37\tflat\n", local.Addr().(*net.TCPAddr).Port, pin)
	id := host.expect(t, "registered", 2)[1]
	list := start(t, "list")
	if row := list.expect(t, "room", 9); strings.Join(row[1:], "\t") != id+"\tŠtáb\tflat\tMod v1\t37\t1\ttrue\t"+pin {
		t.Fatal("incorrect listing")
	}
	list.expect(t, "done", 1)
	start(t, "join\t"+id+"\t"+strings.Repeat("b", 64)+"\tauto").expect(t, "error", 2)
	guest := start(t, "join\t"+id+"\t"+pin+"\trelay")
	j := guest.expect(t, "join", 7)
	if j[3] != pin || j[4] != "flat" || j[5] != "37" || j[6] != "true" {
		t.Fatal("wrong join metadata")
	}
	client, err := net.DialTimeout("tcp4", j[2], time.Second)
	if err != nil {
		t.Fatal(err)
	}
	defer client.Close()
	client.SetDeadline(time.Now().Add(15 * time.Second))
	io.WriteString(client, j[1]+"hello")
	local.SetDeadline(time.Now().Add(8 * time.Second))
	game, err := local.Accept()
	if err != nil {
		t.Fatal(err)
	}
	defer game.Close()
	game.SetDeadline(time.Now().Add(15 * time.Second))
	data := make([]byte, 48+45+5)
	if _, err = io.ReadFull(game, data); err != nil || string(data) != fmt.Sprintf("%s%-45shello", secret, "127.0.0.1") {
		t.Fatal("bridge preface or data", err)
	}
	for _, h := range []helper{host, guest} {
		if h.expect(t, "route", 2)[1] != "relay" {
			t.Fatal("guest relay preference ignored")
		}
	}
	fmt.Fprintln(host.in, "started")
	for {
		if !host.out.Scan() {
			t.Fatal("lost listing")
		}
		if host.out.Text() == "offline" {
			continue
		}
		if host.out.Text() != "registered\t"+id {
			t.Fatal("reconnect code changed")
		}
		break
	}
	start(t, "list").expect(t, "done", 1)
	start(t, "join\t"+id+"\t\tauto").expect(t, "join", 7)
	io.WriteString(game, "ok")
	if _, err = io.ReadFull(client, data[:2]); err != nil || string(data[:2]) != "ok" {
		t.Fatal("unlisting interrupted play", err)
	}
}
