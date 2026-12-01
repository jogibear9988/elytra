/* Generated from mite/modules/network/https.mjs; edit the ESM source. */
(function () {
'use strict';
// mite/modules/network/http/proxy.mjs
function proxyError(code, message, Type = Error) {
  return Object.assign(new Type(message), { code });
}
function proxyConfiguration(env, protocol, { URL, Buffer }) {
  if (env == null) {
    return null;
  }
  if (typeof env !== "object" || Array.isArray(env)) {
    throw proxyError("ERR_INVALID_ARG_TYPE", "proxyEnv must be an object", TypeError);
  }
  const value = protocol === "https:" ? env.https_proxy || env.HTTPS_PROXY : env.http_proxy || env.HTTP_PROXY;
  if (!value) {
    return null;
  }
  const bypass = env.no_proxy || env.NO_PROXY || "";
  if (typeof value !== "string" || typeof bypass !== "string") {
    throw proxyError("ERR_INVALID_ARG_TYPE", "Proxy environment values must be strings", TypeError);
  }
  let url;
  let authorization;
  try {
    if (/[\r\n]/.test(value)) {
      throw new TypeError();
    }
    url = new URL(value);
    if (url.username || url.password) {
      authorization = "Basic " + Buffer.from(
        decodeURIComponent(url.username) + ":" + decodeURIComponent(url.password)
      ).toString("base64");
    }
  } catch {
    throw proxyError("ERR_PROXY_INVALID_CONFIG", "Invalid proxy URL");
  }
  if (!["http:", "https:"].includes(url.protocol)) {
    throw proxyError("ERR_MITE_UNSUPPORTED_API", "Only HTTP and HTTPS proxy URLs are supported");
  }
  return {
    protocol: url.protocol,
    hostname: url.hostname.replace(/^\[|\]$/g, ""),
    port: url.port || (url.protocol === "https:" ? 443 : 80),
    authorization,
    bypass: bypass.toLowerCase().split(",").map((pattern) => pattern.trim()).filter(Boolean)
  };
}
function ipv4Number(address) {
  return address.split(".").reduce((value, octet) => value * 256 + Number(octet), 0);
}
function shouldProxy(proxy, hostname, port, isIP) {
  if (!proxy) {
    return false;
  }
  const host = hostname.toLowerCase();
  const authority = host.includes(":") ? "[" + host + "]:" + port : host + ":" + port;
  return !proxy.bypass.some((pattern) => {
    if (pattern === "*" || pattern === host || pattern === authority) {
      return true;
    }
    if (pattern.startsWith("*.")) {
      return host.endsWith(pattern.slice(1));
    }
    if (pattern.startsWith(".")) {
      return host === pattern.slice(1) || host.endsWith(pattern);
    }
    if (isIP(host) === 4 && pattern.includes("-")) {
      const [first, last, ...rest] = pattern.split("-").map((value) => value.trim());
      if (rest.length === 0 && isIP(first) === 4 && isIP(last) === 4) {
        const address = ipv4Number(host);
        return address >= ipv4Number(first) && address <= ipv4Number(last);
      }
    }
    return false;
  });
}
function openProxyTunnel(proxy, { hostname, port, timeout, request, requestSecure, owner, isIP }, callback) {
  if (typeof callback !== "function") {
    throw proxyError("ERR_INVALID_ARG_TYPE", "Proxy connections require a callback", TypeError);
  }
  port = Number(port);
  const family = isIP(hostname);
  if (!family && !/^[a-z0-9._-]+$/i.test(hostname) || !Number.isInteger(port) || port < 1 || port > 65535) {
    throw proxyError("ERR_INVALID_ARG_VALUE", "Invalid CONNECT destination", TypeError);
  }
  const authority = (family === 6 ? "[" + hostname + "]" : hostname) + ":" + port;
  const headers = { Host: authority };
  if (proxy.authorization) {
    headers["Proxy-Authorization"] = proxy.authorization;
  }
  const makeRequest = proxy.protocol === "https:" ? requestSecure : request;
  const tunnel = makeRequest({
    host: proxy.hostname,
    port: proxy.port,
    path: authority,
    method: "CONNECT",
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
    owner?.removeListener("close", cancel);
    if (error) {
      tunnel.destroy();
    }
    callback(error, socket);
  };
  const cancel = () => finish(proxyError("ECONNRESET", "Request closed before CONNECT completed"));
  owner?.once("close", cancel);
  tunnel.once("error", finish);
  tunnel.once("close", () => {
    if (!completed) {
      finish(proxyError("ERR_PROXY_TUNNEL", "Proxy closed before CONNECT completed"));
    }
  });
  tunnel.once("timeout", () => {
    const error = proxyError("ERR_PROXY_TUNNEL", "CONNECT timed out");
    error.proxyTunnelTimeout = timeout;
    finish(error);
  });
  tunnel.once("connect", (response, socket, head) => {
    if (completed || owner?.destroyed) {
      socket.destroy();
      cancel();
      return;
    }
    if (response.statusCode !== 200) {
      socket.destroy();
      const error = proxyError("ERR_PROXY_TUNNEL", "Proxy rejected CONNECT");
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

// mite/modules/network/http/agent.mjs
function getAgentName(options = {}, secure = false) {
  let key = `${options.host || "localhost"}:${options.port || ""}:${options.localAddress || ""}`;
  if (options.family === 4 || options.family === 6) {
    key += `:${options.family}`;
  }
  if (options.socketPath) {
    key += `:${options.socketPath}`;
  }
  if (!secure) {
    return key;
  }
  for (const field of [
    "ca",
    "cert",
    "clientCertEngine",
    "ciphers",
    "key",
    "pfx",
    "rejectUnauthorized",
    "servername",
    "minVersion",
    "maxVersion",
    "secureProtocol",
    "crl",
    "honorCipherOrder",
    "ecdhCurve",
    "dhparam",
    "secureOptions",
    "sessionIdContext",
    "sigalgs",
    "privateKeyIdentifier",
    "privateKeyEngine"
  ]) {
    const value = options[field];
    const present = ["rejectUnauthorized", "honorCipherOrder", "secureOptions"].includes(field) ? value !== void 0 : !!value;
    key += ":";
    if (present && !(field === "servername" && value === options.host)) {
      key += field === "sigalgs" ? JSON.stringify(value) : String(value);
    }
  }
  return key;
}

// mite/modules/network/https.mjs
function createHttpsModule(host) {
  const agentProxies = /* @__PURE__ */ new WeakMap();
  function unsupported(name) {
    throw Object.assign(new Error(`${name} is not implemented`), {
      code: "ERR_MITE_UNSUPPORTED_API"
    });
  }
  function tlsOptions(config, request2) {
    const options = { ...config.opts };
    for (const key of [
      "path",
      "method",
      "headers",
      "auth",
      "agent",
      "protocol",
      "hostname",
      "port",
      "signal",
      "timeout"
    ]) {
      delete options[key];
    }
    let name = String(request2?.getHeader("host") ?? config.hostname);
    name = name.startsWith("[") ? name.slice(1, name.indexOf("]")) : name.split(":")[0];
    options.host = config.hostname;
    options.servername = config.opts.servername ?? (host.net.isIP(name) ? "" : name);
    options.ALPNProtocols ??= ["http/1.1"];
    if (!Array.isArray(options.ALPNProtocols) || options.ALPNProtocols.some((value) => value !== "http/1.1")) {
      unsupported("HTTPS ALPN other than http/1.1");
    }
    return options;
  }
  const transport = {
    protocol: "https:",
    defaultPort: 443,
    readyEvent: "secureConnect",
    isSocket(socket) {
      return host.tlsHooks.isSocket(socket);
    },
    agentOptions(config, request2) {
      const options = tlsOptions(config, request2);
      host.tlsHooks.validateOptions(options);
      return {
        ...config.opts,
        servername: options.servername,
        ALPNProtocols: options.ALPNProtocols
      };
    },
    createSocket(config, request2) {
      return host.tlsHooks.createSocket(tlsOptions(config, request2));
    }
  };
  function connectThroughProxy(proxy, config, outer, callback) {
    if (typeof callback !== "function") {
      throw proxyError("ERR_INVALID_ARG_TYPE", "Proxy connections require a callback", TypeError);
    }
    openProxyTunnel(
      proxy,
      {
        hostname: config.hostname,
        port: config.opts.port ?? 443,
        timeout: config.opts.timeout,
        request: host.httpHooks.requestPlain,
        requestSecure: request,
        owner: outer,
        isIP: host.net.isIP
      },
      (failure, socket) => {
        if (failure) {
          callback(failure);
          return;
        }
        let wrapped;
        try {
          wrapped = host.tlsHooks.connect({ ...tlsOptions(config, outer), socket });
        } catch (error) {
          socket.destroy();
          callback(error);
          return;
        }
        callback(null, wrapped);
      }
    );
  }
  class Agent extends host.httpHooks.Agent {
    constructor(options = {}) {
      if (options?.maxCachedSessions !== void 0 && options.maxCachedSessions !== 0) {
        unsupported("HTTPS Agent TLS session caching");
      }
      const valid = options && typeof options === "object" && !Array.isArray(options);
      const { proxyEnv, ...agentOptions } = valid ? options : {};
      super(valid ? agentOptions : options);
      agentProxies.set(this, proxyConfiguration(proxyEnv, "https:", host));
      this.protocol = "https:";
      this.defaultPort = 443;
      this.maxCachedSessions = 0;
    }
    getName(options = {}) {
      return getAgentName(options, true);
    }
    createConnection(options, callback) {
      const config = { opts: options, hostname: options.host ?? options.hostname ?? "localhost" };
      const proxy = agentProxies.get(this);
      if (shouldProxy(proxy, config.hostname, options.port ?? 443, host.net.isIP)) {
        return connectThroughProxy(
          proxy,
          config,
          host.httpHooks.requestForConnection(options),
          callback
        );
      }
      const socket = transport.createSocket(config);
      if (callback) {
        socket.once("secureConnect", () => callback(null, socket));
      }
      try {
        socket.connect({
          port: options.port ?? 443,
          host: config.hostname,
          family: options.family,
          lookup: options.lookup,
          hints: options.hints,
          autoSelectFamily: options.autoSelectFamily,
          autoSelectFamilyAttemptTimeout: options.autoSelectFamilyAttemptTimeout
        });
      } catch (error) {
        socket.destroy();
        throw error;
      }
      return socket;
    }
  }
  let globalAgent = new Agent();
  transport.getGlobalAgent = () => globalAgent;
  Object.freeze(transport);
  function request(input, options, callback) {
    return host.httpHooks.request(transport, input, options, callback);
  }
  function get(input, options, callback) {
    const result = request(input, options, callback);
    result.end();
    return result;
  }
  class Server {
    constructor() {
      unsupported("HTTPS servers");
    }
  }
  const shared = {
    Agent,
    request,
    get globalAgent() {
      return globalAgent;
    },
    set globalAgent(value) {
      globalAgent = value;
    }
  };
  Object.defineProperty(host.httpHooks, "https", { value: shared });
  return {
    request,
    get,
    Agent,
    get globalAgent() {
      return shared.globalAgent;
    },
    set globalAgent(value) {
      shared.globalAgent = value;
    },
    Server,
    createServer() {
      unsupported("HTTPS servers");
    }
  };
}
return createHttpsModule;
})()
