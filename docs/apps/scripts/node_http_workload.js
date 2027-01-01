#!/usr/bin/env node
// Deterministic Node.js workload for the world-balance pilot.
// Small HTTP server + client on loopback: GET /hash, POST /echo, GET /json,
// gzip via zlib, keep-alive agent, url/querystring parsing, crypto hashing,
// setTimeout timer. Prints `NODE_DONE <sha256[:16]>`.
'use strict';
const http = require('http');
const crypto = require('crypto');
const zlib = require('zlib');
const { URL } = require('url');
const querystring = require('querystring');

const PORT = 12844;
const sha = (b) => crypto.createHash('sha256').update(b).digest('hex');

function payload(seed, len) {
  const out = Buffer.alloc(len);
  let x = seed >>> 0;
  for (let i = 0; i < len; i++) {
    x = (Math.imul(x, 1664525) + 1013904223) >>> 0;
    out[i] = x & 0xff;
  }
  return out;
}

const server = http.createServer((req, res) => {
  const u = new URL(req.url, 'http://127.0.0.1');
  if (req.method === 'GET' && u.pathname === '/hash') {
    const n = Number(u.searchParams.get('n') || '1024');
    const b = payload(Number(u.searchParams.get('seed') || '1'), n);
    res.setHeader('Content-Type', 'application/json');
    res.end(JSON.stringify({ n, digest: sha(b) }));
  } else if (req.method === 'POST' && u.pathname === '/echo') {
    const chunks = [];
    req.on('data', (c) => chunks.push(c));
    req.on('end', () => {
      const body = Buffer.concat(chunks);
      const digest = sha(body);
      if ((u.searchParams.get('gz') || '') === '1') {
        res.setHeader('Content-Encoding', 'gzip');
        res.end(zlib.gzipSync(Buffer.from(digest)));
      } else {
        res.end(digest);
      }
    });
  } else if (req.method === 'GET' && u.pathname === '/json') {
    const q = querystring.parse(u.search.slice(1));
    res.setHeader('Content-Type', 'application/json');
    res.end(JSON.stringify({ keys: Object.keys(q).sort(), q }));
  } else {
    res.statusCode = 404;
    res.end('nope');
  }
});

function request(opts, body) {
  return new Promise((resolve, reject) => {
    const req = http.request(opts, (res) => {
      const chunks = [];
      res.on('data', (c) => chunks.push(c));
      res.on('end', () => {
        let buf = Buffer.concat(chunks);
        if (res.headers['content-encoding'] === 'gzip') buf = zlib.gunzipSync(buf);
        resolve({ status: res.statusCode, headers: res.headers, body: buf });
      });
    });
    req.on('error', reject);
    if (body) req.write(body);
    req.end();
  });
}

async function main() {
  await new Promise((resolve) => server.listen(PORT, '127.0.0.1', resolve));
  const agent = new http.Agent({ keepAlive: true, maxSockets: 2 });
  const out = [];
  for (let i = 0; i < 12; i++) {
    const r = await request(
      { host: '127.0.0.1', port: PORT, path: `/hash?n=${512 + i * 64}&seed=${i + 1}`, agent },
      null
    );
    if (r.status !== 200) throw new Error('bad status ' + r.status);
    out.push(sha(r.body));
  }
  for (let i = 0; i < 8; i++) {
    const body = payload(100 + i, 4096);
    const r = await request(
      { host: '127.0.0.1', port: PORT, path: `/echo${i % 2 ? '?gz=1' : ''}`, method: 'POST', agent },
      body
    );
    if (r.status !== 200) throw new Error('bad status ' + r.status);
    out.push(r.body.toString('hex'));
    out.push(sha(body));
  }
  const jr = await request(
    { host: '127.0.0.1', port: PORT, path: '/json?b=2&a=1&c=hello%20world', agent },
    null
  );
  out.push(sha(jr.body));
  await new Promise((resolve) => setTimeout(resolve, 15));
  out.push(sha(crypto.randomBytes(32)));
  out.push(sha('node-' + process.version));
  agent.destroy();
  await new Promise((resolve) => server.close(resolve));
  const total = sha(out.join('|'));
  for (let i = 0; i < out.length; i++) console.log(String(i).padStart(2, '0'), out[i].slice(0, 32));
  console.log('NODE_DONE ' + total.slice(0, 16));
}

main().catch((e) => {
  console.error(e);
  process.exit(1);
});
