//! HTTP requests over `dsn_net_request` and `dsn_fetch_to_sd`.
//!
//! A [`Request`] holds its parts by reference and writes the request text the
//! host takes (`"GET <url>\n"`, then a `"Name:value\n"` line per header) only
//! when it is sent, so building one costs a few words of stack:
//!
//! ```ignore
//! use dessen::http::Request;
//!
//! let mut buf = [0u8; 1024];
//! let answer = Request::get("https://example.org/feed").header("Accept", "text/plain").send(&mut buf)?;
//! if answer.status == 200 { show(answer.body) }
//!
//! let saved = Request::get(url).header("Authorization", auth).save_to("/books/a.epub")?;
//! ```

// Only the VM's target sends; a host build has the request text alone, for tests.
#![cfg_attr(not(target_arch = "riscv32"), allow(dead_code))]

use crate::{DSN_ERR_INVALID, DSN_ERR_TOO_BIG};

/// The headers a request carries at most; past them it fails when sent
/// ([`Error::TooBig`](crate::Error::TooBig)).
const MAX_HEADERS: usize = 4;

/// A request: a GET or a POST, its URL, up to four headers and, for a POST, a
/// body. Nothing is checked or written until it is sent: a CR or LF in any
/// part is [`Error::Invalid`](crate::Error::Invalid) then, and the host
/// checks the rest (a printable URL, header names that are tokens; see
/// `docs/writing-apps.md`, Downloads).
#[derive(Clone, Copy)]
pub struct Request<'a> {
    url: &'a [u8],
    headers: [(&'a [u8], &'a [u8]); MAX_HEADERS],
    body: &'a [u8],
    count: u8,
    post: bool,
}

/// What [`Request::send`] got back: the HTTP status, whatever it is (a 401 or
/// a 404 is a status here, not an error), and the body, in the caller's buffer.
#[derive(Clone, Copy)]
pub struct Response<'b> {
    /// The HTTP status: 200, 404, ...
    pub status: u16,
    /// The body, in the buffer `send` was given.
    pub body: &'b [u8],
}

impl<'a> Request<'a> {
    /// A GET of `url`.
    pub fn get(url: &'a (impl AsRef<[u8]> + ?Sized)) -> Request<'a> {
        Request {
            url: url.as_ref(),
            headers: [(&[], &[]); MAX_HEADERS],
            body: &[],
            count: 0,
            post: false,
        }
    }

    /// A POST to `url`, with the [`body`](Request::body) it is given.
    pub fn post(url: &'a (impl AsRef<[u8]> + ?Sized)) -> Request<'a> {
        Request {
            post: true,
            ..Request::get(url)
        }
    }

    /// Adds a header, `name: value`. The host refuses the headers its HTTP
    /// client sets itself (`Host`, `Connection`, `Content-Length`,
    /// `Transfer-Encoding`).
    pub fn header(
        mut self,
        name: &'a (impl AsRef<[u8]> + ?Sized),
        value: &'a (impl AsRef<[u8]> + ?Sized),
    ) -> Request<'a> {
        if let Some(slot) = self.headers.get_mut(usize::from(self.count)) {
            *slot = (name.as_ref(), value.as_ref());
        }
        self.count = self.count.saturating_add(1);
        self
    }

    /// The body a POST sends.
    pub fn body(mut self, body: &'a (impl AsRef<[u8]> + ?Sized)) -> Request<'a> {
        self.body = body.as_ref();
        self
    }

    /// Writes the request text into `out`: its length, or, as the host's
    /// calls answer (in a register, where a `Result` would not fit),
    /// `DSN_ERR_TOO_BIG` when it does not fit or has too many headers, or
    /// `DSN_ERR_INVALID` for a CR or LF in a part.
    #[inline(never)]
    fn head(&self, out: &mut [u8]) -> i32 {
        let Some(headers) = self.headers.get(..usize::from(self.count)) else {
            return DSN_ERR_TOO_BIG;
        };
        let method: &[u8] = if self.post { b"POST" } else { b"GET" };
        let mut at = put(out, 0, method, b' ');
        at = put(out, at, self.url, b'\n');
        for &(name, value) in headers {
            at = put(out, at, name, b':');
            at = put(out, at, value, b'\n');
        }
        at
    }
}

/// Copies `part` into `out` at `at`, then `end`: where the next part goes,
/// or the error `at` already is or this part makes.
fn put(out: &mut [u8], at: i32, part: &[u8], end: u8) -> i32 {
    let Ok(mut at) = usize::try_from(at) else {
        return at;
    };
    for &byte in part {
        if byte == b'\n' || byte == b'\r' {
            return DSN_ERR_INVALID;
        }
        let Some(slot) = out.get_mut(at) else {
            return DSN_ERR_TOO_BIG;
        };
        *slot = byte;
        at += 1;
    }
    let Some(slot) = out.get_mut(at) else {
        return DSN_ERR_TOO_BIG;
    };
    *slot = end;
    at as i32 + 1
}

#[cfg(target_arch = "riscv32")]
mod send {
    use super::{Request, Response};
    use crate::{DSN_ERR_TOO_BIG, Error, dsn_fetch_to_sd, dsn_net_request};

    /// The request text `save_to` writes on its stack: a short one first, so
    /// a usual request costs that much, then the longest the host takes.
    const SHORT_HEAD: usize = 256;
    const LONG_HEAD: usize = 1024;
    /// A text that did not fit its buffer: no call answers it.
    const UNFIT: i32 = i32::MIN;

    impl Request<'_> {
        /// Sends it with `dsn_net_request` and waits for the answer. The
        /// request text goes at the front of `buf` and the answer after it,
        /// so `buf` holds both. Any HTTP status is `Ok`; a request the host
        /// refuses, no answer, or an answer too big for what is left of
        /// `buf` is an [`Error`].
        #[inline(never)]
        pub fn send<'b>(&self, buf: &'b mut [u8]) -> Result<Response<'b>, Error> {
            let length = Error::check(self.head(buf))? as usize;
            let (head, rest) = buf.split_at_mut_checked(length).ok_or(Error::TooBig)?;
            let size = Error::check(dsn_net_request(head, self.body, rest))? as usize;
            let rest: &'b [u8] = rest;
            // The status (big-endian), the length of what comes before the
            // body (0 today), then the body.
            let (&[high, low, skip_high, skip_low], body) =
                rest.split_first_chunk::<4>().ok_or(Error::Io)?;
            let skip = usize::from(u16::from_be_bytes([skip_high, skip_low]));
            let body = body.get(skip..skip + size).ok_or(Error::Io)?;
            Ok(Response {
                status: u16::from_be_bytes([high, low]),
                body,
            })
        }

        /// Downloads it with `dsn_fetch_to_sd` into the file at `path`,
        /// streamed, whole or not at all: the bytes saved. A GET only (a body
        /// is [`Error::Invalid`]). It blocks until the download ends, so draw
        /// what the reader sees first; Back and Home stop it
        /// ([`Error::Cancelled`]), and a server's 401 or 403 is
        /// [`Error::Denied`]. Neither keeps a file.
        pub fn save_to(&self, path: &(impl AsRef<[u8]> + ?Sized)) -> Result<u32, Error> {
            self.save(path.as_ref())
        }

        #[inline(never)]
        fn save(&self, path: &[u8]) -> Result<u32, Error> {
            if !self.body.is_empty() {
                return Err(Error::Invalid);
            }
            let mut answer = self.save_short(path);
            if answer == UNFIT {
                answer = self.save_long(path);
            }
            if answer == UNFIT {
                answer = DSN_ERR_TOO_BIG;
            }
            Error::check(answer)
        }

        // Each buffer on a frame of its own, so a usual request takes only
        // the short one's stack, and a long one only the long one's.
        #[inline(never)]
        fn save_short(&self, path: &[u8]) -> i32 {
            self.save_with(&mut [0; SHORT_HEAD], path)
        }

        #[inline(never)]
        fn save_long(&self, path: &[u8]) -> i32 {
            self.save_with(&mut [0; LONG_HEAD], path)
        }

        /// The download, with the request text in `head`: the call's answer,
        /// or [`UNFIT`] when the text does not fit there.
        #[inline(never)]
        fn save_with(&self, head: &mut [u8], path: &[u8]) -> i32 {
            let length = self.head(head);
            match usize::try_from(length) {
                Ok(length) => head
                    .get(..length)
                    .map_or(UNFIT, |text| dsn_fetch_to_sd(text, path)),
                Err(_) if length == DSN_ERR_TOO_BIG => UNFIT,
                Err(_) => length,
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::{MAX_HEADERS, Request};
    use crate::{DSN_ERR_INVALID, DSN_ERR_TOO_BIG};

    fn head(request: &Request) -> Result<Vec<u8>, i32> {
        let mut out = [0u8; 64];
        let length = request.head(&mut out);
        let text = usize::try_from(length).map_err(|_| length)?;
        Ok(out[..text].to_vec())
    }

    #[test]
    fn a_get_with_headers() {
        let request = Request::get("https://a.test/b")
            .header("Accept", "*/*")
            .header(b"X-Key", b"k 1");
        assert_eq!(
            head(&request).unwrap(),
            b"GET https://a.test/b\nAccept:*/*\nX-Key:k 1\n"
        );
    }

    #[test]
    fn a_post_and_its_body() {
        let request = Request::post("https://a.test/").body("x=1");
        assert_eq!(head(&request).unwrap(), b"POST https://a.test/\n");
        assert_eq!(request.body, b"x=1");
    }

    #[test]
    fn no_line_breaks_in_a_part() {
        let url = Request::get("https://a.test/\r\nHost: b");
        assert_eq!(head(&url), Err(DSN_ERR_INVALID));
        let value = Request::get("https://a.test/").header("X-A", "1\nX-B: 2");
        assert_eq!(head(&value), Err(DSN_ERR_INVALID));
    }

    #[test]
    fn what_does_not_fit_is_too_big() {
        let long = [b'a'; 64];
        assert_eq!(head(&Request::get(&long[..])), Err(DSN_ERR_TOO_BIG));
        // Exactly full: "GET " + 59 bytes + "\n".
        assert_eq!(head(&Request::get(&long[..59])).unwrap().len(), 64);
        let mut many = Request::get("u");
        for _ in 0..=MAX_HEADERS {
            many = many.header("A", "b");
        }
        assert_eq!(head(&many), Err(DSN_ERR_TOO_BIG));
    }
}
