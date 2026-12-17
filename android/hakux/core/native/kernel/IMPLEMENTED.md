# HLE exports added in the hakuX core expansion

This is the audit trail for the functions filled in after the PGR2
(`4d53006e`) log showed eight `kunimpl` I/O imports, and for the safe export
batches that followed. Ordinals are those in `xboxkrnl.exe.def`. "Unlocks" is
the title or class of guest code that can now get past the call; it is not a
claim that a full playthrough was verified on a device.

## IRP and driver I/O (the PGR2 import wall)

| Ord | Export | Behavior | Unlocks |
|---:|---|---|---|
| 59 | `IoAllocateIrp` | Allocates a guest pool IRP: 0x4C-byte header, StackSize x 0x18 stack locations, `IO_TYPE_IRP`, Size/StackCount and stack pointer set. The pool header is `ExFreePool`-compatible. | Homebrew/nxdk drivers; PGR2's import table. |
| 73 | `IoInitializeIrp` | Reinitializes an existing packet in place with the caller's size and stack count. | Drivers that reuse IRPs. |
| 72 | `IoFreeIrp` | Returns an IRP to the guest pool through the same header. | Driver unload paths. |
| 62 | `IoBuildSynchronousFsdRequest` | Builds a read/write IRP with Length/ByteOffset, `SL` major function, UserBuffer, Event and IoStatusBlock; marked for freeing on completion. | PGR2-logged import; synchronous FSD callers. |
| 60 | `IoBuildAsynchronousFsdRequest` | The same without an event, and without the free-on-complete flag. | Overlapped FSD callers. |
| 61 | `IoBuildDeviceIoControlRequest` | Builds a device/internal-device-control IRP with the code and buffer lengths in its stack location. | Homebrew device drivers. |
| 86 | `IofCallDriver` | FASTCALL (ECX/EDX). Dispatches to `DriverObject->MajorFunction[major]` (14 entries at +0x0C) as a guest callout; sets `DeviceObject->CurrentIrp`. No routine means `STATUS_INVALID_DEVICE_REQUEST`. The driver's EAX is the kernel call's result. | PGR2-logged import; any title-supplied driver. |
| 87 | `IofCompleteRequest` | FASTCALL. Copies the driver's IRP IoStatus into the caller's IoStatusBlock, signals its event, marks the stack location pending-returned and frees built IRPs. | PGR2-logged import. |
| 83 | `IoStartPacket` | Queues the IRP on `DEVICE_OBJECT.DeviceQueue` (Busy +0x2B, LIST_ENTRY +0x2C) when busy, otherwise starts it. Key stored in the IRP's overlay. | PGR2-logged import. |
| 81 | `IoStartNextPacket` | Dequeues the next IRP and calls `DriverStartIo`; clears Busy when the queue is empty. | PGR2-logged import (`IsoStartNextPacket` in the log). |
| 82 | `IoStartNextPacketByKey` | The same, selecting an IRP by sort key. | Keyed device queues. |
| 74 | `IoInvalidDeviceRequest` | Completes the IRP with `STATUS_INVALID_DEVICE_REQUEST`. | PGR2-logged import. |
| 359 | `IoMarkIrpMustComplete` | Sets the IRP's must-complete flag. | PGR2-logged import. |
| 77 | `IoQueueThreadIrp` | Links an IRP into the running thread's `IrpList` (+0x134), initializing an otherwise empty head. | Drivers tracking pending IRPs. |
| 85 | `IoSynchronousFsdRequest` | Builds and dispatches an IRP, freeing it on completion; returns the dispatch status. | PGR2-logged import. |

The built-in disc and partitions are still handled by `Nt*File`; these exports
serve drivers the guest creates itself. `STUBS.md` records that boundary.

## File-object and share-access wrappers

| Ord | Export | Behavior | Unlocks |
|---:|---|---|---|
| 75 | `IoQueryFileInformation` | Validates an `IO_TYPE_FILE` object and runs the same information classes as `NtQueryInformationFile`; writes ReturnedLength. | File-system drivers, homebrew libraries that query by object. |
| 63 | `IoCheckShareAccess` | Checks desired read/write/delete access against an existing `SHARE_ACCESS` (including generic bits); optionally updates its counters, else `STATUS_SHARING_VIOLATION`. | Multi-open file drivers. |
| 80 | `IoSetShareAccess` | Initializes the seven-byte `SHARE_ACCESS` for the first opener. | Multi-open file drivers. |
| 78 | `IoRemoveShareAccess` | Decrements its counters on the last close. | Multi-open file drivers. |

## Interlocked and lock-free primitives

| Ord | Export | Behavior | Unlocks |
|---:|---|---|---|
| 19 | `ExInterlockedAddLargeInteger` | 64-bit add of the by-value increment (EDX:EAX where applicable), returning the old 64-bit value. | Guest code using 64-bit statistics. |
| 20 | `ExInterlockedAddLargeStatistic` | FASTCALL 64-bit add of a ULONG. | Interlocked stat counters. |
| 21 | `ExInterlockedCompareExchange64` | 64-bit compare-exchange through guest pointers, returning the old value. | Lock-free guest structures. |
| 32 | `ExfInterlockedInsertHeadList` | Intrusive LIST_ENTRY insert at the head; returns the previous first entry (NULL if empty). | Guest list users. |
| 33 | `ExfInterlockedInsertTailList` | Intrusive insert at the tail; returns the previous last entry. | Guest list users. |
| 34 | `ExfInterlockedRemoveHeadList` | Removes and unlinks the first entry, or NULL. | Guest list users. |
| 56 | `InterlockedFlushSList` | Returns and empties an SLIST_HEADER (Next +0, Depth +4, Sequence +6). | SList users (zero the header first: there is no SList init export). |
| 57 | `InterlockedPopEntrySList` | Pops the first entry, updating Depth/Sequence. | SList users. |
| 58 | `InterlockedPushEntrySList` | Pushes an entry, returning the old first one. | SList users. |

All of these run on the guest's single CPU, so a host memcpy/load-store pair
is atomic with respect to the guest; the disc reader never touches these
structures.

## Exceptions and debug exports

| Ord | Export | Behavior | Unlocks |
|---:|---|---|---|
| 26 | `ExRaiseException` | First-chance dispatch of a caller-built EXCEPTION_RECORD through the existing SEH chain. | Titles/homebrew using C++ or structured exceptions. |
| 27 | `ExRaiseStatus` | Builds a noncontinuable record on the caller's stack and raises it. | `RtlRaiseStatus`-style callers. |
| 6 | `DbgBreakPointWithStatus` | Logs the code and caller; no debugger is attached to break into. | Debug-build titles. |
| 7 | `DbgLoadImageSymbols` | Logs module name and base from its PSTRING. | Debug-build titles. |
| 11 | `DbgUnLoadImageSymbols` | Logs the unloaded module. | Debug-build titles. |
| 10 | `DbgPrompt` | Logs the prompt and returns an empty response. | Debug-build titles/homebrew. |

## Runtime-library long tail (second batch)

These are the counted-string, numeric, context and diagnostic exports in
`rtl_more.c` (kept apart from the hot paths in `rtl.c`). The string layouts
are the Xbox's `ANSI_STRING`/`UNICODE_STRING` (Length and MaximumLength in
bytes, Buffer at +4); the code-page conversions use the same Latin-1
interpretation as `rtl.c`.

| Ord | Export | Behavior | Unlocks |
|---:|---|---|---|
| 261 | `RtlAppendStringToString` | Appends an ANSI_STRING if MaximumLength permits; `STATUS_BUFFER_TOO_SMALL` otherwise. | XAPI and homebrew string builders. |
| 262 | `RtlAppendUnicodeStringToString` | The 16-bit form of the append. | Unicode path/name users. |
| 263 | `RtlAppendUnicodeToString` | Appends a NUL-terminated PCWSTR to a UNICODE_STRING. | Titles mixing wide literals with counted strings. |
| 271 | `RtlCompareUnicodeString` | Lexicographic compare, optional case folding, length difference at the end. | Name and option-table lookups. |
| 272 | `RtlCopyString` | Copies an ANSI_STRING, truncating to the destination's MaximumLength. | XAPI wrappers. |
| 273 | `RtlCopyUnicodeString` | The 16-bit copy. | Wide-string users. |
| 274 | `RtlCreateUnicodeString` | Allocates and copies a NUL-terminated PCWSTR, with a terminator. | Homebrew/nxdk that builds named objects. |
| 275 | `RtlDowncaseUnicodeChar` | Simple one-to-one lowercase for ASCII, Latin-1, Greek, Cyrillic and fullwidth forms. | Case-insensitive text and save names. |
| 276 | `RtlDowncaseUnicodeString` | Downcases in place or into a newly allocated string. | Same. |
| 280 | `RtlEqualUnicodeString` | Length and optional case-insensitive equality. | Name comparisons. |
| 299 | `RtlMultiByteToUnicodeN` | Latin-1 byte-to-WCHAR conversion with the returned byte count. | ANSI file/name handling. |
| 300 | `RtlMultiByteToUnicodeSize` | Returns the byte count a conversion needs. | Sizing buffers. |
| 267 | `RtlCharToInteger` | Parses an ANSI string in a chosen base (auto `0x` for base 0). | Config/registry text. |
| 309 | `RtlUnicodeStringToInteger` | The UNICODE_STRING form. | Same. |
| 292 | `RtlIntegerToChar` | Formats an integer in 2-36 base into a bounded buffer. | Debug and config output. |
| 293 | `RtlIntegerToUnicodeString` | The UNICODE_STRING form, growing the destination if needed. | Same. |
| 281 | `RtlExtendedIntegerMultiply` | Signed 64-bit multiplicand by 32-bit multiplier. | Compiler arithmetic helpers. |
| 282 | `RtlExtendedLargeIntegerDivide` | Unsigned 64/32 divide (`ULONG` divisor) with the 32-bit remainder out. | Compiler arithmetic helpers. |
| 283 | `RtlExtendedMagicDivide` | `(Dividend * Magic) >> (64 + Shift)` with the dividend's sign handled separately and a 128-bit intermediate. | Compiler constant-division helpers. |
| 297 | `RtlMapGenericMask` | Expands generic read/write/execute/all bits through a GENERIC_MAPPING. | Driver access checks. |
| 265 | `RtlCaptureContext` | Fills a CONTEXT with the guest's integer/control registers and segments. | SEH, crash handlers and debug builds. |
| 266 | `RtlCaptureStackBackTrace` | Walks the return-address/frame chain, writes up to 32 addresses and a hash. | Crash reporting and debug builds. |
| 319 | `RtlWalkFrameChain` | The same chain without the hash, for a caller's array. | Stack walkers. |
| 288 | `RtlGetCallersAddress` | Returns the first two return addresses. | Logging. |
| 264 | `RtlAssert` | Logs expression, file, line and message; no debugger is attached. | Debug-build titles. |
| 352 | `RtlRip` | Logs the API, expression and message; continues. | Debug builds. |
| 307 | `RtlUlongByteSwap` | Byte-swaps a ULONG. | Big-endian data formats. |
| 318 | `RtlUshortByteSwap` | Byte-swaps a USHORT. | Same. |
| 310 | `RtlUnicodeToMultiByteN` | WCHAR-to-Latin-1 conversion, `?` for non-Latin-1, with byte count. | ANSI fallback paths. |
| 311 | `RtlUnicodeToMultiByteSize` | Returns the byte count a conversion needs. | Sizing buffers. |

## HAL, queues, object and memory helpers (third batch)

| Ord | Export | Behavior | Unlocks |
|---:|---|---|---|
| 66 | `IoCreateFile` | Opens through the same host-backed namespace and disposition rules as `NtCreateFile`; writes the handle and IoStatusBlock. | Drivers and XAPI file helpers that call the Io form. |
| 90 | `IoDismountVolume` | Logs the device and succeeds; the built-in volumes keep no mount state. | Format/check utilities. |
| 36 | `FscInvalidateIdleBlocks` | Success without a separate cache flush (host page cache). | Dashboard/file-system housekeeping. |
| 96 | `KeBugCheckEx` | Writes code and four parameters to `KiBugCheckData`, then stops with a full log line. | Crash reporting; prevents silent corruption. |
| 39 | `HalDisableSystemInterrupt` | Masks the bus line. | Drivers that mask their interrupt around register updates. |
| 43 | `HalEnableSystemInterrupt` | Unmasks a line that has a connected KINTERRUPT. | The matching enable path. |
| 48 | `HalRequestSoftwareInterrupt` | Readies the scheduler when a DPC is queued, so the DPC interrupt is delivered. | Drivers using `KeInsertQueueDpc` plus a software request. |
| 38 | `HalClearSoftwareInterrupt` | Drops the dispatch hint without cancelling queued DPCs. | The clear side of the same pattern. |
| 278 | `RtlEnterCriticalSectionAndRegion` | Enters the critical section; the region is a no-op (APCs only run in alertable waits). | CRT/XAPI locks on boot paths. |
| 295 | `RtlLeaveCriticalSectionAndRegion` | Leaves the section and its region. | Same. |
| 303 | `RtlRaiseStatus` | Builds a noncontinuable record on the caller's stack and dispatches it, as `ExRaiseStatus`. | Error paths and C++/SEH runtime code. |
| 106 | `KeInitializeDeviceQueue` | Writes the `DeviceQueueObject` header, clears Busy and makes the list empty. | Guest drivers with `IoStartPacket` queues. |
| 115 | `KeInsertDeviceQueue` | Starts the queue when idle, else links the entry at the tail and returns TRUE. | Driver start-I/O serialization. |
| 114 | `KeInsertByKeyDeviceQueue` | Inserts by ascending SortKey. | Keyed I/O ordering. |
| 134 | `KeRemoveDeviceQueue` | Removes the head entry, or clears Busy when empty. | Driver completion paths. |
| 133 | `KeRemoveByKeyDeviceQueue` | Removes the first entry with key at least the requested one (or the last). | Keyed I/O ordering. |
| 135 | `KeRemoveEntryDeviceQueue` | Unlinks a specific entry if Inserted, returning whether it was queued. | Cancellation. |
| 209 | `NtQueryEvent` | Returns EventType and EventState from the dispatcher header. | Homebrew/XAPI diagnostics. |
| 213 | `NtQueryMutant` | Returns CurrentCount, whether the caller owns it, and AbandonedState 0. | Mutant diagnostics. |
| 214 | `NtQuerySemaphore` | Returns CurrentCount and MaximumCount. | Semaphore diagnostics. |
| 146 | `KeSetEventBoostPriority` | Sets the event (no boost in this scheduler). | XAPI wrappers that use the boost form. |
| 163 | `KiUnlockDispatcherDatabase` | Restores the saved IRQL and readies queued DPCs. | Drivers using the Ki lock/unlock pair. |
| 329-331 | `READ_PORT_BUFFER_UCHAR/USHORT/ULONG` | Loops the native IN path over a guest buffer. | Homebrew hardware access, debug readers. |
| 332-334 | `WRITE_PORT_BUFFER_UCHAR/USHORT/ULONG` | Loops the native OUT path over a guest buffer. | Same. |
| 366 | `HalWriteSMCScratchRegister` | Logs once and succeeds; no SMC is present. | Titles probing the SMC. |
| 374 | `MmDbgAllocateMemory` | Allocates and zeroes system memory for the debugger. | Debug builds and memory viewers. |
| 375 | `MmDbgFreeMemory` | Frees the block and returns its page count. | Same. |
| 376 | `MmDbgQueryAvailablePages` | Returns free physical pages. | Same. |
| 377 | `MmDbgReleaseAddress` | No protection was opened, so nothing is restored. | Same. |
| 378 | `MmDbgWriteCheck` | Returns the mapped address and records its physical page in Opaque. | Debugger write access. |
| 188 | `NtCreateDirectoryObject` | Creates a named directory object and returns its handle. | Object-namespace users and homebrew. |
| 239 | `ObCreateObject` | Allocates an object header/body for a known kernel type, optionally names it, and returns the body. | Drivers implementing their own objects. |
| 241 | `ObInsertObject` | Inserts a created object into the handle table (naming it first if requested). | Same. |
| 244 | `ObOpenObjectByPointer` | Validates the type and opens a handle to an object pointer. | Same. |
| 248 | `ObReferenceObjectByPointer` | Validates the type and increments PointerCount. | Same. |
| 251 | `ObfReferenceObject` | FASTCALL PointerCount increment. | Same. |
| 242 | `ObMakeTemporaryObject` | Unlinks the object's name while handles/references keep it alive. | Temporary named objects. |
| 254 | `PsCreateSystemThread` | Creates a default-stack system thread with a return stub, handle and id. | Homebrew/nxdk worker threads. |
| 256 | `PsQueryStatistics` | Reports `Length`, live ThreadCount and HandleCount. | Diagnostics and homebrew. |

## Audit after this work

`xboxkrnl.exe.def` has 371 exports: 34 `DATA` and 337 functions. Of the
functions, **320 are implemented** and **17 are still missing**. Of the 320,
41 are the accepted partial/no-op behaviors listed in `STUBS.md`, leaving
279 clean implementations; all 34 data exports are provided. Across the whole
371-export set that is 354 implemented exports (313 clean plus 41 partial)
and 17 missing functions.

This turn added 107 function names: the 34 I/O/interlocked/debug/exception
exports in the first batch, 30 runtime-library exports in `rtl_more.c`, and
43 HAL/device-queue/object/memory/port exports. The 17 remaining are the I/O
completion set (`IoSetIoCompletion`, `NtCreateIoCompletion`,
`NtQueryIoCompletion`, `NtRemoveIoCompletion`, `NtSetIoCompletion`), the
kernel queue set (`KeInitializeQueue`, `KeInsertHeadQueue`, `KeInsertQueue`,
`KeRemoveQueue`, `KeRundownQueue`), `NtReadFileScatter`,
`NtWriteFileGather`, `KeAlertThread`, `KeAlertResumeThread`,
`KeSetPriorityProcess`, `PsSetCreateThreadNotifyRoutine` and
`XcPKDecPrivate`.

## Hot path

`RtlTryEnterCriticalSection` (ordinal 306) now runs as 70 bytes of guest x86 in
`kernel.c`'s fast-path area instead of entering HLE: a `lock cmpxchg` claims a
free section, a recursive take only bumps LockCount/RecursionCount, anything
else returns FALSE. The HLE implementation in `ke.c` is unchanged and remains
the fallback for `NC_NO_FAST`; `rtl.c` was not touched. Fable and Forza are the
critical-section-heavy titles measured in the existing fast-path notes.
