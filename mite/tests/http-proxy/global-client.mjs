/** Compare global routing, restoration and startup opt-in through the public APIs. */
import assert from 'node:assert/strict';
import { once } from 'node:events';
import http, { globalAgent as importedHttpAgent } from 'node:http';
import https from 'node:https';

const [mode, proxyPort, httpPort, httpsPort] = process.argv.slice(2);
const endpoints = {
  http: 'http://127.0.0.1:' + httpPort + '/',
  https: 'https://127.0.0.1:' + httpsPort + '/'
};

async function read(protocol, label) {
  const request = (protocol === 'http' ? http : https).get(endpoints[protocol] + label);
  const [response] = await once(request, 'response');
  assert.equal(response.statusCode, 200);
  let body = '';
  for await (const bytes of response) {
    body += bytes;
  }
  assert.equal(body, label);
}

async function useFetch(protocol, label) {
  const response = await fetch(endpoints[protocol] + label);
  assert.equal(response.status, 200);
  assert.equal(await response.text(), label);
}

if (mode === 'api') {
  const originalHttp = http.globalAgent;
  const originalHttps = https.globalAgent;
  const proxy = 'http://fixture:proxy%40secret@127.0.0.1:' + proxyPort;
  assert.equal(importedHttpAgent, originalHttp);
  const restore = http.setGlobalProxyFromEnv({ http_proxy: proxy, NO_PROXY: 'elsewhere.test' });
  assert.notEqual(http.globalAgent, originalHttp);
  assert.equal(https.globalAgent, originalHttps);
  assert.equal(importedHttpAgent, originalHttp);
  const configured = http.globalAgent;

  assert.throws(
    () =>
      http.setGlobalProxyFromEnv({
        HTTP_PROXY: proxy,
        HTTPS_PROXY: 'https://127.0.0.1:invalid'
      }),
    { code: 'ERR_PROXY_INVALID_CONFIG' }
  );

  assert.equal(http.globalAgent, configured);
  assert.equal(https.globalAgent, originalHttps);
  http.setGlobalProxyFromEnv({})();
  assert.equal(http.globalAgent, configured);
  await read('http', 'module-forward');
  await read('https', 'module-direct');
  await useFetch('http', 'fetch-tunnel-http');
  await useFetch('https', 'fetch-tunnel-https-fallback');

  const restoreHttps = http.setGlobalProxyFromEnv({ HTTPS_PROXY: proxy, NO_PROXY: '*' });
  assert.notEqual(https.globalAgent, originalHttps);
  await read('https', 'https-bypass');
  await useFetch('https', 'fetch-bypass');
  restoreHttps();
  assert.equal(https.globalAgent, originalHttps);

  http.globalAgent = originalHttp;
  await read('http', 'module-overridden');
  await useFetch('http', 'fetch-after-agent-override');
  restore();
  assert.equal(http.globalAgent, originalHttp);
  assert.equal(https.globalAgent, originalHttps);
  await useFetch('https', 'fetch-restored');

  const restoreRedirect = http.setGlobalProxyFromEnv({ HTTP_PROXY: proxy });
  const redirected = fetch(endpoints.http + 'redirect-entry');
  restoreRedirect();
  const response = await redirected;
  assert.equal(response.redirected, true);
  assert.equal(await response.text(), 'redirect-final');
} else {
  for (const protocol of ['http', 'https']) {
    await read(protocol, 'startup-module-' + protocol);
    await useFetch(protocol, 'startup-fetch-' + protocol);
  }
}
console.log('verified ' + mode);
