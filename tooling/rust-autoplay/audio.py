"""Exact owned AudioContext admission edits, with reversible source checks."""

import hashlib

PINS = {
    "audio_context.rs": "fe74f6db6564f121b535029eaaac5ab186c72fff5b884cdbbffe6b1903b0b494",
}

CONTEXT_FIELDS = """    authorization: Cell<u64>,
    inactive: Cell<bool>,
    // The owning VM outlives its embedder cells and document callbacks.
    #[gc(untraced)]
    vm: NonNull<Vm>,
"""

ADMISSION = """    // Upstream constructor, resume, and source start all use this gate.
    pub(crate) fn allowed_to_start(&self) -> bool {
        if self.inactive.get() || self.context.control_state() == AudioContextState::Closed {
            return false;
        }
        let mut authorization = self.authorization.get();
        let allowed = unsafe {
            firefly_web_audio_may_start(self.context.global_event_target().as_ptr(), &mut authorization)
        };
        self.authorization.set(authorization);
        allowed
    }

    fn validate_queued_start(&self, authorization: u64) -> bool {
        if self.inactive.get() || self.context.control_state() == AudioContextState::Closed {
            return false;
        }
        let global = self.context.global_event_target().as_ptr();
        if unsafe { firefly_web_audio_still_authorized(global, authorization) } {
            return true;
        }
        // A newer explicit resume may already have legitimately admitted this
        // same graph under a newer policy. Discard the old task, not that graph.
        let current = self.authorization.get();
        if current != authorization && unsafe { firefly_web_audio_still_authorized(global, current) } {
            return false;
        }
        self.document_became_inactive();
        self.context.set_control_state(AudioContextState::Suspended);
        self.context.set_rendering_state(AudioContextState::Suspended);
        if self.context.state_value() != AudioContextState::Suspended {
            self.context.set_state(AudioContextState::Suspended);
            with_temporary_execution_context_and_callbacks(self.context.realm(), || {
                self.context.dispatch_statechange();
            });
        }
        false
    }

    fn reject_blocked_resumes(&self, vm: &Vm) {
        self.settle_pending_resume_promises(vm, |promise| self.reject_resume(vm, promise));
    }

    fn reject_resume(&self, vm: &Vm, promise: WebIdlPromise) {
        with_temporary_execution_context_and_callbacks(promise_realm(promise), || {
            reject_promise_with_exception(vm, promise, Exception::Dom(
                "InvalidStateError", Utf16String::from_ascii(b"Audio context cannot start"),
            ));
        });
    }

"""


def compose(name, source):
    if name not in PINS or hashlib.sha256(source.encode()).hexdigest() != PINS[name]:
        raise ValueError(f"Review pinned WebAudio source: {name}")
    changes = []

    def replace(before, after):
        nonlocal source
        if source.count(before) != 1:
            raise ValueError(f"Missing/duplicate WebAudio anchor in {name}: {before[:80]}")
        source = source.replace(before, after)
        changes.append((before, after))

    replace(
        "    output_latency: f64,\n    // FIXME: Reject these promises with InvalidStateError when the document unloads.\n    // https://webaudio.github.io/web-audio-api/#unloading-a-document\n",
        "    output_latency: f64,\n" + CONTEXT_FIELDS,
    )
    replace(
        "    fn web_audio_context_is_allowed_to_start(global: *mut c_void) -> bool;",
        """    fn firefly_web_audio_may_start(global: *mut c_void, authorization: *mut u64) -> bool;
    fn firefly_web_audio_still_authorized(global: *mut c_void, authorization: u64) -> bool;""",
    )
    replace(
        "        let context = allocate(cx.vm(), |defer_gc| Self {",
        "        let vm = NonNull::from(cx.vm());\n        let context = allocate(cx.vm(), |defer_gc| Self {",
    )
    replace(
        "            output_latency: 0.,",
        """            output_latency: 0.,
            authorization: Cell::new(0),
            inactive: Cell::new(false),
            vm,""",
    )
    begin = source.index("        if context.allowed_to_start() {")
    end = source.index("            // 2. Set this [[rendering thread state]]", begin)
    replace(
        source[begin:end],
        """        if context.start_rendering_audio_graph(cx.vm()) {
            context.context.set_control_state(AudioContextState::Running);
""",
    )
    replace(
        ".queue_a_media_element_task(cx.vm(), context, |_, context| {",
        ".queue_a_media_element_task(cx.vm(), (context, context.authorization.get()), |_, (context, authorization)| {",
    )
    replace(
        '                    // 1. Set the state attribute of the AudioContext to "running".',
        """                    if context.inactive.get() || context.context.control_state() != AudioContextState::Running
                        || !context.validate_queued_start(authorization) {
                        return;
                    }
                    // 1. Set the state attribute of the AudioContext to "running".""",
    )
    replace(
        "    pub(crate) fn document_became_inactive(&self) {",
        """    pub(crate) fn document_became_inactive(&self) {
        self.inactive.set(true);
        // SAFETY: document teardown runs while the owning VM is alive.
        self.reject_blocked_resumes(unsafe { self.vm.as_ref() });""",
    )
    begin = source.index("    // https://webaudio.github.io/web-audio-api/#allowed-to-start")
    end = source.index(
        "    // https://webaudio.github.io/web-audio-api/#dom-audiocontext-resume", begin
    )
    replace(source[begin:end], ADMISSION)
    replace(
        'pub(crate) fn resume(&self, cx: &mut CallContext, promise: WebIdlPromise) -> WebIdlResult<()> {\n        // 1. If this’s relevant global object’s associated Document is not fully active then return a promise rejected with "InvalidStateError" DOMException.\n        if !self.context.document_is_fully_active() {',
        'pub(crate) fn resume(&self, cx: &mut CallContext, promise: WebIdlPromise) -> WebIdlResult<()> {\n        // 1. If this’s relevant global object’s associated Document is not fully active then return a promise rejected with "InvalidStateError" DOMException.\n        if self.inactive.get() || !self.context.document_is_fully_active() {',
    )
    begin = source.index("        // 2. Attempt to acquire system resources.\n")
    end = source.index("        // 6. queue a media element task", begin)
    replace(
        source[begin:end],
        """        if !self.start_rendering_audio_graph(vm) {
            self.context.set_control_state(AudioContextState::Suspended);
            self.context.queue_a_media_element_task(vm, (self.this(), promise), |vm, (context, promise)| {
                context.reject_blocked_resumes(vm);
                if let Some(promise) = promise {
                    context.reject_resume(vm, promise);
                }
            });
            return;
        }
        self.context.set_rendering_state(AudioContextState::Running);

""",
    )
    replace(
        "        // 6. queue a media element task to execute the following steps:\n        self.context\n            .queue_a_media_element_task(vm, (self.this(), promise), |vm, (context, promise)| {",
        """        // 6. queue a media element task to execute the following steps:
        self.context
            .queue_a_media_element_task(vm, (self.this(), promise, self.authorization.get()), |vm, (context, promise, authorization)| {
                if !context.validate_queued_start(authorization) {
                    if context.context.control_state() == AudioContextState::Closed {
                        context.reject_blocked_resumes(vm);
                    }
                    if let Some(promise) = promise {
                        context.reject_resume(vm, promise);
                    }
                    return;
                }""",
    )
    replace(
        '                    // 6.5. If the state attribute of the AudioContext is not already "running":\n                    if context.context.state_value() != AudioContextState::Running {',
        """                    // A later explicit suspend must not be undone by an older task.
                    if context.context.control_state() == AudioContextState::Running
                        && context.context.state_value() != AudioContextState::Running
                    {""",
    )
    replace(
        "        self.context.set_control_state(AudioContextState::Closed);",
        "        self.context.set_control_state(AudioContextState::Closed);\n        self.reject_blocked_resumes(cx.vm());",
    )
    replace(
        "    fn start_rendering_audio_graph(&self, vm: &Vm) -> bool {",
        """    fn start_rendering_audio_graph(&self, vm: &Vm) -> bool {
        if !self.allowed_to_start() {
            return false;
        }
""",
    )
    replace(
        "    WebIdlPromise, promise_realm, reject_promise, reject_promise_with_exception, resolve_promise,",
        "    WebIdlPromise, promise_realm, reject_promise_with_exception, resolve_promise,",
    )
    restored = source
    for before, after in reversed(changes):
        if restored.count(after) != 1:
            raise ValueError(f"Ambiguous WebAudio reversal in {name}")
        restored = restored.replace(after, before, 1)
    if hashlib.sha256(restored.encode()).hexdigest() != PINS[name]:
        raise ValueError(f"WebAudio changed bytes outside reviewed edits: {name}")
    return source
