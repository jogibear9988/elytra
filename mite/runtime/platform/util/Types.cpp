/** Inspect LibJS internal classes and backing slots, including revoked Proxies and detached views.
 */
#include "platform/util/Types.h"
#include <LibJS/Runtime/ArrayBuffer.h>
#include <LibJS/Runtime/DataView.h>
#include <LibJS/Runtime/Error.h>
#include <LibJS/Runtime/NativeFunction.h>
#include <LibJS/Runtime/Promise.h>
#include <LibJS/Runtime/TypedArray.h>
#include <LibJS/Runtime/ValueInlines.h>

namespace Mite {
namespace {
    JS::ArrayBuffer* transferable_buffer(JS::Value value)
    {
        if (!value.is_object() || !JS::ArrayBuffer::is_engine_class_of(value.as_object())
            || JS::host_class_of(value.as_object()))
            return nullptr;

        auto& buffer = static_cast<JS::ArrayBuffer&>(value.as_object());
        if (buffer.is_shared_array_buffer() || buffer.is_detached() || !buffer.is_fixed_length()
            || !buffer.detach_key().is_undefined())
            return nullptr;

        return &buffer;
    }

}

GC::Ref<JS::Object> create_util_types_host(JS::Realm& realm)
{
    GC::Root result { JS::Object::create(realm, nullptr) };
    result->define_native_function(
        realm, "isProxy"_utf16,
        +[](JS::VM& vm) -> JS::ThrowCompletionOr<JS::Value> {
            auto value = vm.argument(0);
            return JS::Value(value.is_object() && value.as_object().is_proxy());
        },
        1, JS::default_attributes);
    result->define_native_function(
        realm, "isPromise"_utf16,
        +[](JS::VM& vm) -> JS::ThrowCompletionOr<JS::Value> {
            auto value = vm.argument(0);
            return JS::Value(
                value.is_object() && JS::Promise::is_engine_class_of(value.as_object()));
        },
        1, JS::default_attributes);
    result->define_native_function(
        realm, "isTypedArray"_utf16,
        +[](JS::VM& vm) -> JS::ThrowCompletionOr<JS::Value> {
            auto value = vm.argument(0);
            return JS::Value(
                value.is_object() && JS::TypedArrayBase::is_engine_class_of(value.as_object()));
        },
        1, JS::default_attributes);
    result->define_native_function(
        realm, "isUint8Array"_utf16,
        +[](JS::VM& vm) -> JS::ThrowCompletionOr<JS::Value> {
            auto value = vm.argument(0);
            return JS::Value(value.is_object()
                && JS::TypedArrayBase::is_engine_class_of(value.as_object())
                && static_cast<JS::TypedArrayBase&>(value.as_object()).kind()
                    == JS::TypedArrayBase::Kind::Uint8Array);
        },
        1, JS::default_attributes);
    result->define_native_function(
        realm, "isDataView"_utf16,
        +[](JS::VM& vm) -> JS::ThrowCompletionOr<JS::Value> {
            auto value = vm.argument(0);
            return JS::Value(
                value.is_object() && JS::DataView::is_engine_class_of(value.as_object()));
        },
        1, JS::default_attributes);
    result->define_native_function(
        realm, "isArrayBufferView"_utf16,
        +[](JS::VM& vm) -> JS::ThrowCompletionOr<JS::Value> {
            auto value = vm.argument(0);
            return JS::Value(value.is_object()
                && (JS::DataView::is_engine_class_of(value.as_object())
                    || JS::TypedArrayBase::is_engine_class_of(value.as_object())));
        },
        1, JS::default_attributes);
    result->define_native_function(
        realm, "isAnyArrayBuffer"_utf16,
        +[](JS::VM& vm) -> JS::ThrowCompletionOr<JS::Value> {
            auto value = vm.argument(0);
            return JS::Value(
                value.is_object() && JS::ArrayBuffer::is_engine_class_of(value.as_object()));
        },
        1, JS::default_attributes);
    result->define_native_function(
        realm, "isArrayBuffer"_utf16,
        +[](JS::VM& vm) -> JS::ThrowCompletionOr<JS::Value> {
            auto value = vm.argument(0);
            return JS::Value(value.is_object()
                && JS::ArrayBuffer::is_engine_class_of(value.as_object())
                && !static_cast<JS::ArrayBuffer&>(value.as_object()).is_shared_array_buffer());
        },
        1, JS::default_attributes);
    result->define_native_function(
        realm, "isSharedArrayBuffer"_utf16,
        +[](JS::VM& vm) -> JS::ThrowCompletionOr<JS::Value> {
            auto value = vm.argument(0);
            return JS::Value(value.is_object()
                && JS::ArrayBuffer::is_engine_class_of(value.as_object())
                && static_cast<JS::ArrayBuffer&>(value.as_object()).is_shared_array_buffer());
        },
        1, JS::default_attributes);
    return *result;
}

GC::Ref<JS::Object> create_structured_clone_types_host(JS::Realm& realm)
{
    // Own pristine native function objects instead of trusting the mutable
    // public util.types namespace during a clone operation.
    GC::Root result { create_util_types_host(realm) };
    result->define_native_function(
        realm, "isOrdinaryObject"_utf16,
        +[](JS::VM& vm) -> JS::ThrowCompletionOr<JS::Value> {
            auto value = vm.argument(0);
            return JS::Value(value.is_object()
                && value.as_object().engine_class_id() == JS_LAYOUT_CLASS_ID_OBJECT
                && !JS::host_class_of(value.as_object()));
        },
        1, JS::default_attributes);
    result->define_native_function(
        realm, "isCloneableError"_utf16,
        +[](JS::VM& vm) -> JS::ThrowCompletionOr<JS::Value> {
            auto value = vm.argument(0);
            return JS::Value(value.is_object() && JS::Error::is_engine_class_of(value.as_object())
                && !JS::host_class_of(value.as_object()));
        },
        1, JS::default_attributes);
    result->define_native_function(
        realm, "collectionKind"_utf16,
        +[](JS::VM& vm) -> JS::ThrowCompletionOr<JS::Value> {
            auto value = vm.argument(0);
            if (!value.is_object())
                return JS::Value(0);
            switch (value.as_object().engine_class_id()) {
            case JS_LAYOUT_CLASS_ID_MAP:
                return JS::Value(1);
            case JS_LAYOUT_CLASS_ID_SET:
                return JS::Value(2);
            default:
                return JS::Value(0);
            }
        },
        1, JS::default_attributes);
    result->define_native_function(
        realm, "canTransferBuffer"_utf16,
        +[](JS::VM& vm) -> JS::ThrowCompletionOr<JS::Value> {
            return JS::Value(transferable_buffer(vm.argument(0)) != nullptr);
        },
        1, JS::default_attributes);
    result->define_native_function(
        realm, "detachTransferBuffer"_utf16,
        +[](JS::VM& vm) -> JS::ThrowCompletionOr<JS::Value> {
            auto* buffer = transferable_buffer(vm.argument(0));
            if (!buffer)
                return vm.throw_completion<JS::TypeError>("Invalid worker transfer buffer"_utf16);
            TRY(JS::detach_array_buffer(vm, *buffer));
            return JS::js_undefined();
        },
        1, JS::default_attributes);
    return *result;
}
}
