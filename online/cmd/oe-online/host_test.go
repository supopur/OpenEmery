package main

import (
	"testing"
	"time"
)

func TestGate(t *testing.T) {
	var g gate
	now := time.Now()
	if !g.admit("a", now) || !g.admit("a", now) || g.admit("a", now) || !g.admit("b", now) {
		t.Fatal("one source may hold only two unsettled connections")
	}
	g.done("a", true, now)
	g.done("a", true, now)
	for range guestFailures {
		if !g.admit("a", now) {
			t.Fatal("locked out too early")
		}
		g.done("a", false, now)
	}
	if g.admit("a", now) {
		t.Fatal("repeated failures not locked out")
	}
	if !g.admit("a", now.Add(guestLockout+time.Second)) {
		t.Fatal("lockout did not end")
	}
}
