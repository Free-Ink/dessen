//! Why a call failed: its `DSN_ERR_*` code, as a type.

use crate::{
    DSN_ERR_CANCELLED, DSN_ERR_DENIED, DSN_ERR_FORMAT, DSN_ERR_INVALID, DSN_ERR_IO,
    DSN_ERR_TOO_BIG, DSN_ERR_UNAVAILABLE,
};

/// A refused or failed call, from its `DSN_ERR_*` code.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Error {
    /// A bad argument: a path, a request or a name the call cannot take.
    Invalid,
    /// Storage or the network failed.
    Io,
    /// It did not fit the buffer it was given; nothing was written.
    TooBig,
    /// The host or the board has no such service.
    Unavailable,
    /// Refused by the host, or by the server (a 401 or 403 on a download).
    Denied,
    /// The reader stopped it (Back or Home on a download); nothing was kept.
    Cancelled,
    /// Data the host cannot read: a picture `image_convert` cannot decode, or
    /// a file `image::draw` cannot draw.
    Format,
    /// A code this SDK does not know.
    Other(i32),
}

impl From<i32> for Error {
    /// The error a call's negative answer stands for: `Error::from(answer)`.
    #[inline(never)]
    fn from(code: i32) -> Error {
        match code {
            DSN_ERR_INVALID => Error::Invalid,
            DSN_ERR_IO => Error::Io,
            DSN_ERR_TOO_BIG => Error::TooBig,
            DSN_ERR_UNAVAILABLE => Error::Unavailable,
            DSN_ERR_DENIED => Error::Denied,
            DSN_ERR_CANCELLED => Error::Cancelled,
            DSN_ERR_FORMAT => Error::Format,
            other => Error::Other(other),
        }
    }
}

// The calls that answer with these exist only on the VM's target.
#[cfg_attr(not(target_arch = "riscv32"), allow(dead_code))]
impl Error {
    /// A call's answer: its value when it is not negative, else the error.
    #[inline(never)]
    pub(crate) fn check(answer: i32) -> Result<u32, Error> {
        u32::try_from(answer).map_err(|_| Error::from(answer))
    }
}
