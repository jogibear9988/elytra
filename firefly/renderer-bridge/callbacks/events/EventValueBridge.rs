// The Rust event owns the payload. The C++ gate owns realm policy and copies.
use core::ffi::c_void;

use libjs_rust::api::{Gc, Realm, Throw, Value};

use crate::bindings::event_target::CppEvent;
use crate::bindings::{CallContext, WebIdlResult};

unsafe extern "C" {
    fn firefly_event_value_changed(event: *mut c_void, writer: *mut c_void);
    fn firefly_event_value_read(realm: *mut c_void, event: *mut c_void, value: &mut u64) -> bool;
}

pub(crate) fn changed(event: &CppEvent, writer: Option<Gc<Realm>>) {
    let writer = writer.map_or(core::ptr::null_mut(), |realm| realm.as_ptr().cast());
    // SAFETY: The event and optional realm are live on this agent during the call.
    unsafe { firefly_event_value_changed(event.as_ptr(), writer) };
}

pub(crate) fn read(event: &CppEvent, cx: &CallContext, value: Value) -> WebIdlResult<Value> {
    // CallContext's result realm can be the event's realm. The policy checks the
    // realm of the executing getter, as it did in the C++ binding.
    let realm = cx
        .vm()
        .current_realm()
        .expect("an event getter runs in a realm");
    let mut raw = value.to_raw();
    // SAFETY: The C++ gate borrows all three arguments during this call.
    let allowed =
        unsafe { firefly_event_value_read(realm.as_ptr().cast(), event.as_ptr(), &mut raw) };
    // SAFETY: The gate always returns a native JS value or a native thrown value.
    let result = unsafe { Value::from_raw(raw) };
    if allowed {
        Ok(result)
    } else {
        Err(Throw::new(result).into())
    }
}
