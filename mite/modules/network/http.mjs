/**
 * Assemble one HTTP builtin per runtime/realm from explicit protocol, message,
 * client and server boundaries. Native dependencies come from the embedding
 * loader; the private HTTPS transport hook never becomes a public export.
 */
import createHttpProtocol from './http/protocol.mjs';
import createHttpMessages from './http/messages.mjs';
import createHttpClient from './http/client.mjs';
import createHttpServer from './http/server.mjs';
import createHttpAgent from './http/agent.mjs';
import { openProxyTunnel, proxyConfiguration, proxyError, shouldProxy } from './http/proxy.mjs';

export default function createHttpModule(host) {
  const protocol = createHttpProtocol(host.native);
  const messages = createHttpMessages(host, protocol);
  const agents = createHttpAgent(host, 'http:', (options, callback, proxy) => {
    for (const key of ['socketPath', 'localAddress', 'localPort', 'proxyEnv']) {
      if (options[key] !== undefined) {
        protocol.unsupported(`HTTP connection option ${key}`);
      }
    }
    if (options.path != null) {
      protocol.unsupported('HTTP Unix-domain connections');
    }
    if (proxy) {
      const connection = { host: proxy.hostname, port: proxy.port };
      if (proxy.protocol === 'https:') {
        return host.tlsHooks.connect(
          {
            ...connection,
            servername: host.net.isIP(proxy.hostname) ? '' : proxy.hostname,
            ALPNProtocols: ['http/1.1']
          },
          callback
        );
      }
      return host.net.createConnection(connection, callback);
    }
    // HTTP's request path is not a Unix-domain socket path. Forward only
    // connection fields to the genuine TCP connector.
    return host.net.createConnection({
      port: options.port ?? 80,
      host: options.host ?? options.hostname ?? 'localhost',
      family: options.family,
      lookup: options.lookup,
      hints: options.hints,
      autoSelectFamily: options.autoSelectFamily,
      autoSelectFamilyAttemptTimeout: options.autoSelectFamilyAttemptTimeout,
      noDelay: options.noDelay ?? true,
      keepAlive: false,
      highWaterMark: options.highWaterMark
    });
  });
  let globalAgent = agents.globalAgent;
  let fetchAgents = { http: false, https: false };
  const client = createHttpClient(host, protocol, messages, {
    ...agents,

    getGlobalAgent: () => globalAgent
  });
  const server = createHttpServer(host, protocol, messages);
  Object.defineProperty(host.clientHooks, 'request', { value: client.requestWithTransport });
  Object.defineProperty(host.clientHooks, 'Agent', { value: agents.Agent });
  Object.defineProperty(host.clientHooks, 'requestPlain', { value: client.request });
  Object.defineProperty(host.clientHooks, 'requestForConnection', {
    value: agents.requestForConnection
  });

  Object.defineProperty(host.clientHooks, 'fetchAgents', { value: () => fetchAgents });

  class FetchHttpAgent extends agents.Agent {
    #proxy;

    constructor(proxy) {
      super();
      this.#proxy = proxy;
    }

    createConnection(options, callback) {
      if (!shouldProxy(this.#proxy, options.host, options.port, host.net.isIP)) {
        return super.createConnection(options, callback);
      }
      openProxyTunnel(
        this.#proxy,
        {
          hostname: options.host,
          port: options.port,
          timeout: options.timeout,
          request: client.request,
          requestSecure: host.clientHooks.https.request,
          owner: agents.requestForConnection(options),
          isIP: host.net.isIP
        },
        callback
      );
    }
  }

  function setGlobalProxyFromEnv(env = host.process.env) {
    if (!env || typeof env !== 'object' || Array.isArray(env)) {
      throw proxyError('ERR_INVALID_ARG_TYPE', 'proxyEnv must be an object', TypeError);
    }
    const settings = {
      HTTP_PROXY: env.http_proxy || env.HTTP_PROXY,
      HTTPS_PROXY: env.https_proxy || env.HTTPS_PROXY,
      NO_PROXY: env.no_proxy || env.NO_PROXY
    };
    if (!settings.HTTP_PROXY && !settings.HTTPS_PROXY) {
      return () => {};
    }

    host.loadHttps();
    const secure = host.clientHooks.https;
    const httpProxy = proxyConfiguration(settings, 'http:', host);
    const previousHttp = globalAgent;
    const previousHttps = secure.globalAgent;
    const previousFetch = fetchAgents;

    // Build the replacement agents before changing any global state. Fetch
    // uses HTTPS_PROXY or falls back to HTTP_PROXY for its HTTPS dispatcher.
    const nextHttp = settings.HTTP_PROXY ? new agents.Agent({ proxyEnv: settings }) : previousHttp;
    const nextHttps = settings.HTTPS_PROXY
      ? new secure.Agent({ proxyEnv: settings })
      : previousHttps;
    const nextFetch = {
      http: httpProxy ? new FetchHttpAgent(httpProxy) : false,
      https: new secure.Agent({
        proxyEnv: { ...settings, HTTPS_PROXY: settings.HTTPS_PROXY || settings.HTTP_PROXY }
      })
    };
    globalAgent = nextHttp;
    secure.globalAgent = nextHttps;
    fetchAgents = nextFetch;
    return function restore() {
      if (settings.HTTP_PROXY) {
        globalAgent = previousHttp;
      }
      if (settings.HTTPS_PROXY) {
        secure.globalAgent = previousHttps;
      }
      fetchAgents = previousFetch;
    };
  }

  return {
    Agent: agents.Agent,

    get globalAgent() {
      return globalAgent;
    },

    set globalAgent(value) {
      globalAgent = value;
    },

    setGlobalProxyFromEnv,
    Server: server.Server,
    ServerResponse: messages.ServerResponse,
    OutgoingMessage: messages.OutgoingMessage,
    IncomingMessage: messages.IncomingMessage,
    ClientRequest: client.ClientRequest,
    request: client.request,
    get: client.get,
    createServer: server.createServer,
    METHODS: protocol.METHODS,
    STATUS_CODES: protocol.STATUS_CODES,
    validateHeaderName: protocol.validateHeaderName,
    validateHeaderValue: protocol.validateHeaderValue,
    maxHeaderSize: 16384
  };
}
