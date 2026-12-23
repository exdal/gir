//! What a pass opens over, and what its end gives back for it.

use crate::{Access, ValueId};

mod sealed {
    pub trait Sealed {}
}

/// Every resource a pass uses with its access.
///
/// The end of a pass over an array gives the array's ids back. A slice or a `Vec` has a length only known at run time,
/// so there the end gives nothing.
pub trait Attachments: sealed::Sealed {
    type Ids: PassIds;

    #[doc(hidden)]
    fn as_attachments(&self) -> &[(ValueId, Access)];
}

/// What the end of a pass gives back: `[ValueId; N]`, or `()`.
pub trait PassIds: sealed::Sealed {
    #[doc(hidden)]
    fn from_ids(ids: &[ValueId]) -> Self;
}

impl<const N: usize> sealed::Sealed for [(ValueId, Access); N] {}
impl<const N: usize> Attachments for [(ValueId, Access); N] {
    type Ids = [ValueId; N];

    fn as_attachments(&self) -> &[(ValueId, Access)] {
        self
    }
}

impl sealed::Sealed for [(ValueId, Access)] {}
impl Attachments for [(ValueId, Access)] {
    type Ids = ();

    fn as_attachments(&self) -> &[(ValueId, Access)] {
        self
    }
}

impl sealed::Sealed for Vec<(ValueId, Access)> {}
impl Attachments for Vec<(ValueId, Access)> {
    type Ids = ();

    fn as_attachments(&self) -> &[(ValueId, Access)] {
        self
    }
}

impl<const N: usize> sealed::Sealed for [ValueId; N] {}
impl<const N: usize> PassIds for [ValueId; N] {
    fn from_ids(ids: &[ValueId]) -> Self {
        core::array::from_fn(|index| ids[index])
    }
}

impl sealed::Sealed for () {}
impl PassIds for () {
    fn from_ids(_: &[ValueId]) -> Self {}
}
