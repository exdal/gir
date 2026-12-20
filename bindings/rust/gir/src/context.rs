//! Contexts: the immediate model's begin and submit, over a plan cache.

use core::fmt;
use core::ptr::NonNull;

use gir_sys as sys;

use crate::module::Module;
use crate::{Driver, Error, Result, SyncPoint};

/// Records frames and runs them through a driver, caching a plan per frame shape.
///
/// A frame that differs from an earlier one only in payload (handles, sizes, push bytes, dispatch
/// counts, callbacks) reuses its plan.
pub struct Context {
    raw: NonNull<sys::GirContext>,
    driver: Driver,
    last_sync_point: Option<SyncPoint>,
}

/// What a context did so far.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub struct ContextStats {
    pub frames: u64,
    pub hits: u64,
    /// Includes compiles that failed.
    pub misses: u64,
    /// Frames that failed to compile, which ran nothing and cached nothing.
    pub failures: u64,
    pub compile_ns: u64,
    pub last_compile_ns: u64,
    /// Calls and passes dropped for errors while recording.
    pub record_errors: u64,
    /// Transient images that took over the image of one whose last use had passed.
    pub transient_images_shared: u64,
    /// Plans in the cache.
    pub cached: u32,
}

/// A frame that went out.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub struct Submitted {
    /// Reached once the frame's work is done, and is waited on with the context's driver.
    pub sync_point: SyncPoint,
    /// The swapchain still presents but no longer matches its surface exactly.
    pub suboptimal: bool,
}

impl Context {
    /// A context with a ring of its own, so it waits on its own frames only. [`Error::Driver`] when the
    /// driver has no rings.
    pub fn new(driver: &Driver) -> Result<Self> {
        driver.idle();
        // SAFETY: the driver lives at a stable address while the clone below keeps its owner alive
        let raw = unsafe { sys::gir_context_new(driver.as_raw()) };
        let raw = NonNull::new(raw).ok_or(Error::Driver)?;

        Ok(Self {
            raw,
            driver: driver.clone(),
            last_sync_point: None,
        })
    }

    pub fn driver(&self) -> &Driver {
        &self.driver
    }

    pub fn as_raw(&self) -> *mut sys::GirContext {
        self.raw.as_ptr()
    }

    /// The point of the last frame whose work went out, kept when its submit failed after, such as
    /// with [`Error::OutOfDate`] from a present.
    pub fn last_sync_point(&self) -> Option<SyncPoint> {
        self.last_sync_point
    }

    /// Keeps a point a submit gave, which is zero when no work went out.
    pub(crate) fn note_sync_point(&mut self, sync_point: SyncPoint) {
        if sync_point.value != 0 {
            self.last_sync_point = Some(sync_point);
        }
    }

    /// Starts a frame, waiting for its slot of the context's ring. Ids and pointers from earlier frames
    /// are void. A module dropped without [`Module::submit`] records nothing, and the next begin, or the
    /// context's drop, aborts its frame.
    pub fn begin(&mut self) -> Result<Module<'_>> {
        self.driver.idle();
        let mut module = core::ptr::null_mut();
        // SAFETY: the context is live, and the module it reuses lives as long as the borrow
        Error::check(unsafe { sys::gir_begin(self.raw.as_ptr(), &mut module) })?;
        let module = NonNull::new(module).ok_or(Error::Driver)?;

        // SAFETY: the module belongs to this context, which the returned module borrows
        Ok(unsafe { Module::for_context(module, self) })
    }

    pub fn stats(&self) -> ContextStats {
        // SAFETY: the context is live
        let stats = unsafe { sys::gir_context_stats(self.raw.as_ptr()) };

        ContextStats {
            frames: stats.frames,
            hits: stats.hits,
            misses: stats.misses,
            failures: stats.failures,
            compile_ns: stats.compile_ns,
            last_compile_ns: stats.last_compile_ns,
            record_errors: stats.record_errors,
            transient_images_shared: stats.transient_images_shared,
            cached: stats.cached,
        }
    }

    /// Frees cached memory. Plans are never reused where invalid, so this is never needed for
    /// correctness.
    pub fn flush(&mut self) {
        self.driver.idle();
        // SAFETY: the context is live and not running a frame
        unsafe { sys::gir_context_flush(self.raw.as_ptr()) };
    }
}

impl Drop for Context {
    fn drop(&mut self) {
        // freeing waits on the driver, which a callback of a running frame must not do
        if self.driver.is_busy() {
            log::error!("gir: a context dropped inside a record callback is leaked");

            return;
        }

        // SAFETY: the context is live, and the driver outlives this call through self.driver
        unsafe { sys::gir_context_free(self.raw.as_ptr()) };
    }
}

impl fmt::Debug for Context {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.debug_struct("Context").field("raw", &self.raw).finish()
    }
}
