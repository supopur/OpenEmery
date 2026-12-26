package lobby

import (
	"fmt"
	"log"
	"net"
	"os"
	"sync"
	"time"

	"golang.org/x/time/rate"
)

// Memory use stays bounded even with spoofed UDP sources.
type sources struct {
	sync.Mutex
	entries map[string]*rate.Limiter
	reset   time.Time
}

func (s *sources) allow(ip string, perSec rate.Limit, burst int) bool {
	s.Lock()
	defer s.Unlock()
	if time.Now().After(s.reset) {
		s.entries = make(map[string]*rate.Limiter)
		s.reset = time.Now().Add(time.Minute)
	}
	l := s.entries[ip]
	if l == nil {
		if len(s.entries) >= 4096 {
			return false
		}
		l = rate.NewLimiter(perSec, burst)
		s.entries[ip] = l
	}
	return l.Allow()
}

// Concurrent use per source. Entries exist only while something is held.
type shares struct {
	sync.Mutex
	held map[string]int
}

func (s *shares) take(source string, limit int) bool {
	s.Lock()
	defer s.Unlock()
	if s.held == nil {
		s.held = make(map[string]int)
	}
	if s.held[source] >= limit {
		return false
	}
	s.held[source]++
	return true
}

func (s *shares) release(source string) {
	s.Lock()
	defer s.Unlock()
	if s.held[source]--; s.held[source] <= 0 {
		delete(s.held, source)
	}
}

// Bytes relayed per source and UTC day, so one client cannot spend the whole
// daily budget. Held in memory; the persisted global budget still applies.
type allowance struct {
	sync.Mutex
	day   string
	used  map[string]int64
	limit int64
}

func (a *allowance) take(source string, n int64) bool {
	a.Lock()
	defer a.Unlock()
	if day := time.Now().UTC().Format("2006-01-02"); a.day != day || a.used == nil {
		a.day = day
		a.used = make(map[string]int64)
	}
	used, known := a.used[source]
	if !known && len(a.used) >= 65536 {
		// Evict one entry to keep memory bounded while still enforcing per-source limits.
		for k := range a.used {
			delete(a.used, k)
			break
		}
	}
	if used+n > a.limit {
		return false
	}
	a.used[source] = used + n
	return true
}

// Reserve in 16 MiB blocks before forwarding. Persist the high water mark so a
// service restart cannot reset the daily allowance. Count both relay directions.
type budget struct {
	sync.Mutex
	path, day              string
	used, limit, remaining int64
}

func (b *budget) take(n int64) bool {
	b.Lock()
	defer b.Unlock()
	day := time.Now().UTC().Format("2006-01-02")
	if b.day != day {
		b.day = day
		b.used = 0
		b.remaining = 0
		if b.path != "" {
			file, err := os.Open(b.path)
			if err == nil {
				var date string
				var count int64
				_, err = fmt.Fscan(file, &date, &count)
				file.Close()
				if err != nil || count < 0 || count > b.limit {
					b.used = b.limit
					return false
				}
				if day == date {
					b.used = count
				}
			} else if !os.IsNotExist(err) {
				b.used = b.limit
				return false
			}
		}
	}
	if b.remaining < n {
		add := min(int64(16<<20), b.limit-b.used)
		if b.remaining+add < n {
			return false
		}
		next := b.used + add
		if b.path != "" {
			tmp := b.path + ".tmp"
			if os.WriteFile(tmp, []byte(fmt.Sprintf("%s %d\n", day, next)), 0600) != nil || os.Rename(tmp, b.path) != nil {
				return false
			}
		}
		if b.used < b.limit*8/10 && next >= b.limit*8/10 {
			log.Print("relay reached 80% of UTC daily budget")
		}
		if next == b.limit {
			log.Print("relay reserved last block of UTC daily budget")
		}
		b.used = next
		b.remaining += add
	}
	b.remaining -= n
	return true
}

func remoteIP(c net.Conn) string {
	return c.RemoteAddr().(*net.TCPAddr).IP.String()
}
