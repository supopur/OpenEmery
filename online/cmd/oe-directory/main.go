// oe-directory provides room discovery, signaling, paired forwarding and STUN.
package main

import (
	"crypto/tls"
	"flag"
	"log"
	"net"
	"openemery.org/online/internal/lobby"
	"openemery.org/online/internal/wire"
)

func main() {
	address := flag.String("listen", ":8443", "TLS address")
	stun := flag.String("stun", ":3478", "UDP address (empty disables STUN)")
	cert := flag.String("cert", "cert.pem", "server certificate")
	key := flag.String("key", "key.pem", "server key")
	state := flag.String("state", "relay-budget", "persistent UTC daily byte reservation")
	daily := flag.Int64("daily", 20_000_000_000, "bytes forwarded per UTC day")
	flag.Parse()
	if *daily < 1 || *daily > 1<<50 {
		log.Fatal("invalid daily budget")
	}
	pair, err := tls.LoadX509KeyPair(*cert, *key)
	if err != nil {
		log.Fatal(err)
	}
	listener, err := tls.Listen("tcp", *address, &tls.Config{MinVersion: tls.VersionTLS13, NextProtos: []string{wire.Version}, Certificates: []tls.Certificate{pair}})
	if err != nil {
		log.Fatal(err)
	}
	if *stun != "" {
		addr, err := net.ResolveUDPAddr("udp4", *stun)
		if err != nil {
			log.Fatal(err)
		}
		socket, err := net.ListenUDP("udp4", addr)
		if err != nil {
			log.Fatal(err)
		}
		go func() { log.Fatal(lobby.STUN(socket)) }()
	}
	log.Printf("OpenEmery directory on %s, STUN %s, relay budget %d bytes/day", listener.Addr(), *stun, *daily)
	log.Fatal(lobby.New(*state, *daily).Serve(listener))
}
