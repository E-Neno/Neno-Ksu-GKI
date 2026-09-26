import http from 'node:http';

// Internal initialize completes at its matching RPC response, NOT SSE EOF.
// A phone may legitimately keep its response stream open after that event.
export function postMcpHandshake({ endpoint, path, headers, body, agent, expectedId,
  maxBytes = 1024 * 1024, timeoutMs = 10000 }) {
  return new Promise((resolve, reject) => {
    let settled = false;
    let response;
    let timer;
    const finish = (error, result) => {
      if (settled) return;
      settled = true;
      clearTimeout(timer);
      if (error) reject(error); else resolve(result);
      response?.destroy();
      upstream.destroy();
    };
    const upstream = http.request({ host: endpoint.host, port: endpoint.port, path,
      method: 'POST', headers: { ...headers, 'content-length': body.length }, agent }, (res) => {
      response = res;
      const status = res.statusCode || 502;
      const type = String(res.headers['content-type'] || '').split(';')[0].trim();
      const chunks = [];
      let size = 0;
      const inspect = (ended) => {
        const buffered = Buffer.concat(chunks);
        const result = { status, headers: res.headers, body: buffered };
        if (expectedId === undefined || status < 200 || status >= 300) {
          if (ended || status === 202) finish(null, result);
          return;
        }
        try {
          const messages = [];
          if (type === 'application/json' && ended) messages.push(JSON.parse(buffered.toString('utf8')));
          else if (type === 'text/event-stream') {
            const frames = buffered.toString('utf8').replaceAll('\r\n', '\n').split('\n\n');
            frames.pop();
            for (const frame of frames) {
              const data = frame.split('\n').filter((line) => line.startsWith('data:'))
                .map((line) => line.slice(5).replace(/^ /, '')).join('\n');
              if (data) messages.push(JSON.parse(data));
            }
          }
          const rpc = messages.find((msg) => msg?.jsonrpc === '2.0' && msg.id === expectedId);
          if (rpc) finish(null, { ...result, rpc });
          else if (ended) finish(new Error('MCP initialize response missing matching JSON-RPC result'));
        } catch { finish(new Error('MCP initialize response contains invalid JSON')); }
      };
      res.on('data', (chunk) => {
        if (settled) return;
        size += chunk.length;
        if (size > maxBytes) { finish(new Error('MCP handshake response too large')); return; }
        chunks.push(chunk);
        if (type === 'text/event-stream') inspect(false);
      });
      res.on('end', () => inspect(true));
      res.on('error', (error) => finish(error));
      res.on('aborted', () => finish(new Error('MCP handshake response aborted')));
      if (status === 202) inspect(false);
    });
    // Socket inactivity is insufficient: heartbeat comments can keep it alive forever.
    timer = setTimeout(() => finish(new Error('MCP handshake timeout')), timeoutMs);
    timer.unref();
    upstream.on('error', (error) => finish(error));
    upstream.end(body);
  });
}
