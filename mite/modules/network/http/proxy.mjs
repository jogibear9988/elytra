/** Select a proxy from explicit Agent configuration without looking up destination addresses. */

export function proxyError(code, message, Type = Error) {
  return Object.assign(new Type(message), { code });
}

export function proxyConfiguration(env, protocol, { URL, Buffer }) {
  if (env == null) {
    return null;
  }
  if (typeof env !== 'object' || Array.isArray(env)) {
    throw proxyError('ERR_INVALID_ARG_TYPE', 'proxyEnv must be an object', TypeError);
  }
  const value =
    protocol === 'https:' ? env.https_proxy || env.HTTPS_PROXY : env.http_proxy || env.HTTP_PROXY;
  if (!value) {
    return null;
  }
  const bypass = env.no_proxy || env.NO_PROXY || '';
  if (typeof value !== 'string' || typeof bypass !== 'string') {
    throw proxyError('ERR_INVALID_ARG_TYPE', 'Proxy environment values must be strings', TypeError);
  }

  let url;
  let authorization;
  try {
    if (/[\r\n]/.test(value)) {
      throw new TypeError();
    }
    url = new URL(value);
    if (url.username || url.password) {
      authorization =
        'Basic ' +
        Buffer.from(
          decodeURIComponent(url.username) + ':' + decodeURIComponent(url.password)
        ).toString('base64');
    }
  } catch {
    // The configuration string can contain userinfo. Keep it out of errors.
    throw proxyError('ERR_PROXY_INVALID_CONFIG', 'Invalid proxy URL');
  }
  if (!['http:', 'https:'].includes(url.protocol)) {
    throw proxyError('ERR_MITE_UNSUPPORTED_API', 'Only HTTP and HTTPS proxy URLs are supported');
  }
  return {
    protocol: url.protocol,
    hostname: url.hostname.replace(/^\[|\]$/g, ''),
    port: url.port || (url.protocol === 'https:' ? 443 : 80),
    authorization,
    bypass: bypass
      .toLowerCase()
      .split(',')
      .map((pattern) => pattern.trim())
      .filter(Boolean)
  };
}

function ipv4Number(address) {
  return address.split('.').reduce((value, octet) => value * 256 + Number(octet), 0);
}

export function shouldProxy(proxy, hostname, port, isIP) {
  if (!proxy) {
    return false;
  }
  const host = hostname.toLowerCase();
  const authority = host.includes(':') ? '[' + host + ']:' + port : host + ':' + port;
  return !proxy.bypass.some((pattern) => {
    if (pattern === '*' || pattern === host || pattern === authority) {
      return true;
    }
    if (pattern.startsWith('*.')) {
      return host.endsWith(pattern.slice(1));
    }
    if (pattern.startsWith('.')) {
      return host === pattern.slice(1) || host.endsWith(pattern);
    }
    if (isIP(host) === 4 && pattern.includes('-')) {
      const [first, last, ...rest] = pattern.split('-').map((value) => value.trim());
      if (rest.length === 0 && isIP(first) === 4 && isIP(last) === 4) {
        const address = ipv4Number(host);
        return address >= ipv4Number(first) && address <= ipv4Number(last);
      }
    }
    return false;
  });
}

export function forwardTarget(hostname, port, path, URL, isIP) {
  const family = isIP(hostname);
  if (!family && !/^[a-z0-9._-]+$/i.test(hostname)) {
    throw proxyError('ERR_INVALID_ARG_VALUE', 'Invalid HTTP proxy destination', TypeError);
  }
  const authority =
    (family === 6 ? '[' + hostname + ']' : hostname) + (port === 80 ? '' : ':' + port);
  const origin = 'http://' + authority;
  if (path === '*') {
    return origin;
  }
  if (path.startsWith('/') && !/[#\\]/.test(path)) {
    // Prefix the literal origin-form target, including double slashes and escaped octets.
    return origin + path;
  }
  if (/^http:\/\//i.test(path)) {
    let target;
    try {
      target = new URL(path);
    } catch {
      throw proxyError('ERR_INVALID_ARG_VALUE', 'Invalid absolute proxy request target', TypeError);
    }
    if (
      !target.username &&
      !target.password &&
      !target.hash &&
      target.origin === new URL(origin).origin
    ) {
      return target.href;
    }
  }
  throw proxyError(
    'ERR_INVALID_ARG_VALUE',
    'Proxy request target must use the configured HTTP origin',
    TypeError
  );
}

/** Establish a CONNECT tunnel using the ordinary HTTP parser and socket handoff. */
export function openProxyTunnel(
  proxy,
  { hostname, port, timeout, request, requestSecure, owner, isIP },
  callback
) {
  if (typeof callback !== 'function') {
    throw proxyError('ERR_INVALID_ARG_TYPE', 'Proxy connections require a callback', TypeError);
  }
  port = Number(port);
  const family = isIP(hostname);
  if (
    (!family && !/^[a-z0-9._-]+$/i.test(hostname)) ||
    !Number.isInteger(port) ||
    port < 1 ||
    port > 65535
  ) {
    throw proxyError('ERR_INVALID_ARG_VALUE', 'Invalid CONNECT destination', TypeError);
  }
  const authority = (family === 6 ? '[' + hostname + ']' : hostname) + ':' + port;
  const headers = { Host: authority };
  if (proxy.authorization) {
    headers['Proxy-Authorization'] = proxy.authorization;
  }

  // Only the CONNECT authority and explicit proxy credentials go to the
  // proxy. Destination headers, TLS policy and custom roots remain separate.
  const makeRequest = proxy.protocol === 'https:' ? requestSecure : request;
  const tunnel = makeRequest({
    host: proxy.hostname,
    port: proxy.port,
    path: authority,
    method: 'CONNECT',
    headers,
    timeout,
    agent: false
  });
  let completed = false;

  const finish = (error, socket) => {
    if (completed) {
      socket?.destroy();
      return;
    }
    completed = true;
    owner?.removeListener('close', cancel);
    if (error) {
      tunnel.destroy();
    }
    callback(error, socket);
  };

  const cancel = () => finish(proxyError('ECONNRESET', 'Request closed before CONNECT completed'));

  owner?.once('close', cancel);

  tunnel.once('error', finish);

  tunnel.once('close', () => {
    if (!completed) {
      finish(proxyError('ERR_PROXY_TUNNEL', 'Proxy closed before CONNECT completed'));
    }
  });

  tunnel.once('timeout', () => {
    const error = proxyError('ERR_PROXY_TUNNEL', 'CONNECT timed out');
    error.proxyTunnelTimeout = timeout;
    finish(error);
  });

  tunnel.once('connect', (response, socket, head) => {
    if (completed || owner?.destroyed) {
      socket.destroy();
      cancel();
      return;
    }
    if (response.statusCode !== 200) {
      socket.destroy();
      const error = proxyError('ERR_PROXY_TUNNEL', 'Proxy rejected CONNECT');
      error.statusCode = response.statusCode;
      finish(error);
      return;
    }
    if (head.length) {
      socket.unshift(head);
    }
    finish(null, socket);
  });

  tunnel.end();
}
