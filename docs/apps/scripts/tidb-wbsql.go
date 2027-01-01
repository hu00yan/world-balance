package main

import (
	"database/sql"
	"fmt"
	"os"
	"strconv"
	"time"

	_ "github.com/go-sql-driver/mysql"
)

func splitmix64(x uint64) uint64 {
	x += 0x9e3779b97f4a7c15
	z := x
	z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9
	z = (z ^ (z >> 27)) * 0x94d049bb133111eb
	return z ^ (z >> 31)
}

func fnvAdd(h uint64, s string) uint64 {
	for i := 0; i < len(s); i++ {
		h ^= uint64(s[i])
		h *= 0x100000001b3
	}
	h ^= '\n'
	h *= 0x100000001b3
	return h
}

func main() {
	dsn := "root@tcp(127.0.0.1:4000)/?timeout=10s&readTimeout=20s&writeTimeout=20s"
	if len(os.Args) > 1 {
		dsn = os.Args[1]
	}
	seed := uint64(7)
	if len(os.Args) > 2 {
		s, _ := strconv.ParseUint(os.Args[2], 10, 64)
		seed = s
	}
	db, err := sql.Open("mysql", dsn)
	if err != nil {
		panic(err)
	}
	defer db.Close()
	ready := false
	for i := 0; i < 20000; i++ {
		if db.Ping() == nil {
			ready = true
			break
		}
		time.Sleep(500 * time.Millisecond)
	}
	if !ready {
		fmt.Println("SQL_ERR ping timeout")
		os.Exit(1)
	}
	fmt.Println("SQL_READY")
	must := func(e error) {
		if e != nil {
			panic(e)
		}
	}
	_, err = db.Exec("DROP DATABASE IF EXISTS wb")
	must(err)
	_, err = db.Exec("CREATE DATABASE wb")
	must(err)
	_, err = db.Exec("USE wb")
	must(err)
	_, err = db.Exec("CREATE TABLE t (id INT PRIMARY KEY, k VARCHAR(32), v BIGINT)")
	must(err)
	for i := 0; i < 64; i++ {
		x := splitmix64(seed + uint64(i))
		_, err = db.Exec("INSERT INTO t VALUES (?,?,?)", i, fmt.Sprintf("k%02d", i%16), int64(x>>2))
		must(err)
	}
	tx, err := db.Begin()
	must(err)
	for i := 0; i < 16; i++ {
		_, err = tx.Exec("UPDATE t SET v = v + ? WHERE id = ?", int64(i*7), i)
		must(err)
	}
	must(tx.Commit())
	_, err = db.Exec("DELETE FROM t WHERE id >= 56")
	must(err)
	rows, err := db.Query("SELECT id, k, v FROM t ORDER BY id")
	must(err)
	h := uint64(0xcbf29ce484222325)
	n := 0
	for rows.Next() {
		var id int
		var k string
		var v int64
		must(rows.Scan(&id, &k, &v))
		h = fnvAdd(h, fmt.Sprintf("%d|%s|%d", id, k, v))
		n++
	}
	rows.Close()
	var sum string
	must(db.QueryRow("SELECT CAST(SUM(v) AS CHAR) FROM t").Scan(&sum))
	var cnt int
	must(db.QueryRow("SELECT COUNT(*) FROM t WHERE k LIKE 'k0%'").Scan(&cnt))
	h = fnvAdd(h, sum)
	fmt.Printf("SQL rows=%d sum=%s k0=%d hash=%016x\n", n, sum, cnt, h)
}
