//! The driver a context runs frames through.

use core::cell::Cell;
use core::fmt;
use core::ptr::NonNull;
use std::rc::Rc;

use gir_sys as sys;

use crate::{Domain, Error, ExecutionModel, PipelineId, PipelineInfo, Result, SyncPoint};

/// What keeps a driver's `GirDriver` alive, and notes when gir is running a frame on it.
pub(crate) trait DriverOwner {
    /// Set while gir runs a frame on the driver, so callbacks cannot reenter it.
    fn busy(&self) -> &Cell<bool>;
}

/// A cheap handle to a driver. It keeps the driver's owner alive, and is not thread-safe because gir
/// is not.
#[derive(Clone)]
pub struct Driver {
    owner: Rc<dyn DriverOwner>,
    raw: NonNull<sys::GirDriver>,
}

/// Clears the driver's busy flag when the frame call returns or unwinds.
pub(crate) struct Busy<'d>(&'d Cell<bool>);

impl Drop for Busy<'_> {
    fn drop(&mut self) {
        self.0.set(false);
    }
}

impl Driver {
    /// # Safety
    ///
    /// `raw` must stay valid and at its address for as long as `owner` lives.
    pub(crate) unsafe fn new(owner: Rc<dyn DriverOwner>, raw: NonNull<sys::GirDriver>) -> Self {
        Self { owner, raw }
    }

    pub fn as_raw(&self) -> *const sys::GirDriver {
        self.raw.as_ptr()
    }

    fn raw(&self) -> &sys::GirDriver {
        // SAFETY: the owner keeps the driver alive and in place, see Driver::new
        unsafe { self.raw.as_ref() }
    }

    /// Panics when called from a callback while gir runs a frame on this driver.
    pub(crate) fn idle(&self) {
        assert!(
            !self.owner.busy().get(),
            "gir: the driver is running a frame, a record callback may only call into gir through its Recorder"
        );
    }

    pub(crate) fn is_busy(&self) -> bool {
        self.owner.busy().get()
    }

    /// Marks the driver busy until the guard drops.
    pub(crate) fn enter(&self) -> Busy<'_> {
        self.idle();
        self.owner.busy().set(true);

        Busy(self.owner.busy())
    }

    /// How passes render and pipelines read descriptors.
    pub fn execution_model(&self) -> ExecutionModel {
        ExecutionModel::from_bits_retain(self.raw().execution_model as u32)
    }

    pub fn create_pipeline(&self, info: &PipelineInfo<'_>) -> Result<PipelineId> {
        self.idle();
        let driver = self.raw();
        let create = driver.create_pipeline.ok_or(Error::Unsupported)?;
        let mut pipeline = sys::GIR_INVALID_PIPELINE;
        // SAFETY: the info and everything it points to live through the call, the driver copies them
        let result = info.with_raw(|raw| unsafe { create(driver.user, raw, &mut pipeline) });
        Error::check(result)?;

        Ok(PipelineId(pipeline))
    }

    /// # Safety
    ///
    /// No frame in flight may still use the pipeline, and no module recorded afterwards may bind it.
    pub unsafe fn destroy_pipeline(&self, pipeline: PipelineId) {
        self.idle();
        let driver = self.raw();
        if let Some(destroy) = driver.destroy_pipeline {
            // SAFETY: the caller promises the pipeline is unused
            unsafe { destroy(driver.user, pipeline.0) };
        }
    }

    /// Waits until the point is reached, or fails with [`Error::Timeout`]. A timeout of 0 only polls.
    pub fn wait(&self, sync_point: SyncPoint, timeout_ns: u64) -> Result<()> {
        self.idle();
        // SAFETY: the driver is live, and the busy check keeps this out of a running frame
        let result = unsafe { sys::gir_wait(self.as_raw(), sync_point.to_raw(), timeout_ns) };

        Error::check(result)
    }

    /// The last point submitted on the queue that runs `domain`.
    pub fn last_sync_point(&self, domain: Domain) -> SyncPoint {
        self.idle();
        // SAFETY: the driver is live
        let point = unsafe { sys::gir_last_sync_point(self.as_raw(), domain.bits() as sys::GirDomainFlag) };

        SyncPoint::from_raw(point)
    }

    /// The pipeline reflection plans read, owned by the driver.
    pub(crate) fn pipelines(&self) -> *const sys::GirPipelineBindings {
        &self.raw().pipelines
    }
}

impl fmt::Debug for Driver {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.debug_struct("Driver")
            .field("raw", &self.raw)
            .field("execution_model", &self.execution_model())
            .finish()
    }
}
