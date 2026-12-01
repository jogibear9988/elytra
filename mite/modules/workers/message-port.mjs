/** Message ports share the Worker snapshot codec and use owner-loop event delivery. */
export default function createMessagePorts({
  native,
  EventEmitter,
  tick,
  immediate,
  clone,
  clonePolicy,
  transfers,
  status
}) {
  const capacity = 64;
  const byteCapacity = 16 * 1024 * 1024;
  const ports = new WeakMap();
  const referencedPorts = new Set();
  const secret = {};

  function portState(port) {
    const state = ports.get(port);
    if (!state) {
      throw Object.assign(new TypeError('Invalid MessagePort receiver'), {
        code: 'ERR_INVALID_ARG_TYPE'
      });
    }
    return state;
  }

  function localRef(port, ref) {
    if (ref) {
      if (!referencedPorts.size) {
        native.localPortRef(true);
      }
      referencedPorts.add(port);
    } else if (referencedPorts.delete(port) && !referencedPorts.size) {
      native.localPortRef(false);
    }
  }

  function takeQueued(state) {
    const wire = state.queue.shift();
    state.bytes -= wire.byteLength;
    if (state.dispatchRemaining) {
      state.dispatchRemaining--;
    }
    return wire;
  }

  function receiveMessageOnPort(port) {
    const state = portState(port);
    const wire = state.queue.length
      ? takeQueued(state)
      : state.local
        ? undefined
        : native.parentReceive();
    if (state.local && state.peerClosed) {
      state.pump();
    }
    return wire === undefined ? undefined : { message: clone.decode(wire) };
  }

  function close(port, state, schedule) {
    state.closed = true;
    state.updateRef();

    schedule(() => {
      state.queue.length = 0;
      state.bytes = 0;
      port.emit('close');
    });
  }

  class MessagePort extends EventEmitter {
    constructor(token, local = false) {
      super();
      if (token !== secret) {
        throw Object.assign(new TypeError('Constructor cannot be called'), {
          code: 'ERR_CONSTRUCT_CALL_INVALID'
        });
      }
      clonePolicy.markAsUncloneable(this);
      const state = {
        local,
        peer: null,
        peerClosed: false,
        closed: false,
        queue: [],
        bytes: 0,
        started: false,
        scheduled: false,
        dispatchRemaining: 0,
        explicitRef: null
      };
      ports.set(this, state);

      state.updateRef = () => {
        const referenced =
          !state.closed && (state.explicitRef ?? this.listenerCount('message') > 0);
        if (local) {
          localRef(this, referenced);
        } else if (!state.closed) {
          native.parentRef(referenced);
        }
      };

      state.pump = () => {
        if (
          state.scheduled ||
          state.closed ||
          (!state.started && !(state.peerClosed && !state.queue.length))
        ) {
          return;
        }
        state.scheduled = true;

        const drain = () => {
          state.scheduled = false;
          // Synchronous receives inside listeners also consume this turn's allowance.
          state.dispatchRemaining = state.queue.length;
          while (state.dispatchRemaining && !state.closed && state.started) {
            const listeners = this.listenerCount('message');
            if (!listeners && !local) {
              break;
            }
            const wire = takeQueued(state);
            if (listeners) {
              this.emit('message', clone.decode(wire));
            }
          }
          state.dispatchRemaining = 0;
          if (!state.closed && state.peerClosed && !state.queue.length) {
            close(this, state, immediate);
          } else if (local && state.queue.length) {
            state.pump();
          }
        };

        if (local) {
          immediate(drain).unref();
        } else {
          tick(drain);
        }
      };

      state.admit = (wire) => {
        if (state.queue.length >= capacity || state.bytes + wire.byteLength > byteCapacity) {
          return false;
        }
        state.queue.push(wire);
        state.bytes += wire.byteLength;
        return true;
      };

      if (!local) {
        this.on('newListener', (event) => {
          if (event === 'message') {
            state.started = true;

            tick(() => {
              state.updateRef();
              state.pump();
            });
          }
        });

        this.on('removeListener', (event) => {
          if (event === 'message') {
            state.updateRef();
          }
        });

        native.parentSubscribe((kind, wire) => {
          if (state.closed) {
            return;
          }
          if (kind === 'message') {
            if (!state.admit(wire)) {
              this.close();
              this.emit(
                'messageerror',
                Object.assign(new Error('Worker receive queue is full'), {
                  code: 'ERR_WORKER_MESSAGING_FAILED'
                })
              );
            } else {
              state.pump();
            }
          } else if (kind === 'close') {
            close(this, state, (callback) => callback());
          }
        });

        native.parentRef(false);
      }
    }

    on(event, listener) {
      const result = super.on(event, listener);
      startOnLocalListener(this, event);
      return result;
    }

    addListener(event, listener) {
      return this.on(event, listener);
    }

    prependListener(event, listener) {
      const result = super.prependListener(event, listener);
      startOnLocalListener(this, event);
      return result;
    }

    removeListener(event, listener) {
      const state = portState(this);
      const hadListener = state.local && event === 'message' && this.listenerCount(event);
      const result = super.removeListener(event, listener);
      if (hadListener && !this.listenerCount(event)) {
        state.explicitRef = null;
        state.updateRef();
      }
      return result;
    }

    off(event, listener) {
      return this.removeListener(event, listener);
    }

    postMessage(value, transferList) {
      const state = portState(this);
      if (state.closed && !state.local) {
        return;
      }
      if (state.local && !arguments.length) {
        throw Object.assign(new TypeError('A message value is required'), {
          code: 'ERR_MISSING_ARGS'
        });
      }
      const buffers = transfers.prepare(transferList);
      const wire = clone.encode(value, buffers);
      transfers.validate(buffers);
      if (state.local) {
        const peer = state.peer && portState(state.peer);
        if (peer && !peer.admit(wire)) {
          status(native.queueFull);
        }
        transfers.finish(buffers);
        peer?.pump();
      } else {
        status(native.parentPost(wire));
        transfers.finish(buffers);
      }
    }

    start() {
      const state = portState(this);
      state.started = true;
      state.pump();
    }

    ref() {
      const state = portState(this);
      state.explicitRef = true;
      state.updateRef();
      return state.local ? undefined : this;
    }

    unref() {
      const state = portState(this);
      state.explicitRef = false;
      state.updateRef();
      return state.local ? undefined : this;
    }

    hasRef() {
      const state = portState(this);
      return !state.closed && (state.explicitRef ?? this.listenerCount('message') > 0);
    }

    close() {
      const state = portState(this);
      if (state.closed) {
        return;
      }
      if (!state.local) {
        native.parentClose();

        close(this, state, (notify) =>
          tick(() => {
            native.parentFinishClose();
            notify();
          })
        );

        return;
      }
      const peer = state.peer;
      state.peer = null;
      close(this, state, immediate);
      if (peer) {
        const peerState = portState(peer);
        peerState.peer = null;
        peerState.peerClosed = true;
        peerState.pump();
      }
    }
  }

  function startOnLocalListener(port, event) {
    const state = portState(port);
    if (state.local && event === 'message' && port.listenerCount(event) === 1) {
      state.explicitRef = null;
      state.started = true;
      state.updateRef();
      state.pump();
    }
  }

  class MessageChannel {
    constructor() {
      this.port1 = new MessagePort(secret, true);
      this.port2 = new MessagePort(secret, true);
      portState(this.port1).peer = this.port2;
      portState(this.port2).peer = this.port1;
    }
  }

  return {
    MessagePort,
    MessageChannel,
    receiveMessageOnPort,
    parentPort: native.isMainThread ? null : new MessagePort(secret)
  };
}
