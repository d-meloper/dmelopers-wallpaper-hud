use minisign_verify::{PublicKey, Signature};
use std::ffi::c_void;
use std::panic::{catch_unwind, AssertUnwindSafe};
use std::{slice, str};

const MAX_KEY_BYTES: usize = 4 * 1024;
const MAX_SIGNATURE_BYTES: usize = 16 * 1024;
const MAX_METADATA_BYTES: usize = 8 * 1024 * 1024;

unsafe fn bounded_bytes<'a>(ptr: *const u8, len: usize, max: usize) -> Option<&'a [u8]> {
    if ptr.is_null() || len == 0 || len > max {
        return None;
    }
    // The caller owns a readable buffer of len bytes for the lifetime of the call.
    Some(unsafe { slice::from_raw_parts(ptr, len) })
}

unsafe fn parse_inputs(
    key: *const u8,
    key_len: usize,
    signature: *const u8,
    signature_len: usize,
) -> Option<(PublicKey, Signature)> {
    let key = str::from_utf8(unsafe { bounded_bytes(key, key_len, MAX_KEY_BYTES)? })
        .ok()?
        .trim();
    let signature =
        str::from_utf8(unsafe { bounded_bytes(signature, signature_len, MAX_SIGNATURE_BYTES)? })
            .ok()?;
    let public_key = if key.contains('\n') {
        PublicKey::decode(key).ok()?
    } else {
        PublicKey::from_base64(key).ok()?
    };
    Some((public_key, Signature::decode(signature).ok()?))
}

/// Verifies a prehashed Minisign signature over the supplied exact bytes.
///
/// # Safety
/// Non-null pointers must reference their declared number of readable bytes.
#[no_mangle]
pub unsafe extern "C" fn hud_minisign_verify_bytes(
    key: *const u8,
    key_len: usize,
    signature: *const u8,
    signature_len: usize,
    payload: *const u8,
    payload_len: usize,
) -> i32 {
    let verified = catch_unwind(|| {
        let (key, signature) = unsafe { parse_inputs(key, key_len, signature, signature_len)? };
        let payload = unsafe { bounded_bytes(payload, payload_len, MAX_METADATA_BYTES)? };
        key.verify(payload, &signature, false).ok()
    });
    i32::from(matches!(verified, Ok(Some(()))))
}

/// Verifies a large file from a bounded reader. The callback returns the count,
/// zero at its end of stream, or a negative error code.
///
/// # Safety
/// Non-null byte pointers must be readable for their declared lengths. `read`
/// may write up to its supplied capacity and must keep `context` valid during
/// the call. The callback must return normally on every invocation.
#[no_mangle]
pub unsafe extern "C" fn hud_minisign_verify_stream(
    key: *const u8,
    key_len: usize,
    signature: *const u8,
    signature_len: usize,
    context: *mut c_void,
    read: Option<unsafe extern "C" fn(*mut c_void, *mut u8, usize) -> isize>,
) -> i32 {
    let verified = catch_unwind(AssertUnwindSafe(|| {
        let read = read?;
        let (key, signature) = unsafe { parse_inputs(key, key_len, signature, signature_len)? };
        let mut verifier = key.verify_stream(&signature).ok()?;
        let mut buffer = [0u8; 64 * 1024];
        loop {
            let count = unsafe { read(context, buffer.as_mut_ptr(), buffer.len()) };
            if count == 0 {
                break;
            }
            verifier.update(buffer.get(..usize::try_from(count).ok()?)?);
        }
        verifier.finalize().ok()
    }));
    i32::from(matches!(verified, Ok(Some(()))))
}
