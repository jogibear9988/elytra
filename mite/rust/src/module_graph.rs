//! Native module-record access for Mite's synchronous CommonJS-to-ESM boundary.

use crate::libjs_for_mite::api::{vm_from_abi, JSModule, JSObject, Module, JSVM};
use crate::libjs_for_mite::runtime::cyclic_module::ModuleStatus;
use std::collections::HashSet;

#[repr(u32)]
pub enum ModuleGraphState {
    Synchronous,
    Asynchronous,
    Evaluating,
    Incomplete,
}

/// Inspect the actual, loaded static graph without running its code.
/// The caller roots the module and calls on the owning VM thread.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn mite_inspect_module_graph(root: *const JSModule) -> ModuleGraphState {
    let mut pending = vec![root.cast::<Module>()];
    let mut seen = HashSet::new();
    while let Some(module) = pending.pop() {
        if !seen.insert(module) {
            continue;
        }

        // SAFETY: The root and each reached dependency are live module records.
        let module = unsafe { &*module };
        let Some(cyclic) = module.as_cyclic_module() else {
            continue;
        };
        match cyclic.status() {
            ModuleStatus::Linking | ModuleStatus::Evaluating => {
                return ModuleGraphState::Evaluating;
            }
            ModuleStatus::New => return ModuleGraphState::Incomplete,
            _ => {}
        }
        if cyclic.has_top_level_await() || cyclic.status() == ModuleStatus::EvaluatingAsync {
            return ModuleGraphState::Asynchronous;
        }
        pending.extend(
            cyclic
                .requested_modules()
                .iter()
                .map(|request| cyclic.get_imported_module(request).as_ptr().cast_const()),
        );
    }

    ModuleGraphState::Synchronous
}

/// Return the canonical live namespace of a successfully evaluated, rooted module.
/// The returned object is owned by the module.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn mite_module_namespace(
    vm: *mut JSVM,
    module: *const JSModule,
) -> *mut JSObject {
    // SAFETY: The embedding adapter passes a live module and its owning VM.
    let (vm, module) = unsafe { (vm_from_abi(vm), &*module.cast::<Module>()) };
    module.get_module_namespace(vm).as_ptr().cast()
}
