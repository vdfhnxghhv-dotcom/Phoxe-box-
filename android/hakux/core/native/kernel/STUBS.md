# Kernel exports that don't do the Xbox kernel's work

Some exports are accepted here without doing what the Xbox kernel does. Each
row says what happens instead, and why that is enough or what is missing.

An export this kernel doesn't implement at all stops the guest when called
("kunimpl"). A title's unimplemented imports are named when its XBE loads
(`hakuX-native-imports`), and `tools/native/imports.py` lists them over a
census (`tools/native/census.sh`).

| Export | Here | Why |
|---|---|---|
| `KeStallExecutionProcessor` | returns at once | The emulated devices answer at once; a busy wait would only slow the guest. |
| `HalRegisterShutdownNotification`, `HalIsResetOrShutdownPending` | nothing, 0 | No shutdown in the guest: the app ends the process. |
| `HalWriteSMBusValue` | ignored | The SMBus devices' settings (the SMC's LED and fan, the video encoder) have no effect here. |
| `FscSetCacheSize` | nothing | No file-system cache of its own: the host's page cache serves the disc and the drives. |
| `PhyInitialize`, `PhyGetLinkState` | 0 | No network: the link reads as down. |
| `NtProtectVirtualMemory`, `MmSetAddressProtect` | recorded, not enforced | Guest memory has no per-page protection; `NtQueryVirtualMemory` reports what was set. |
| `MmUnmapIoSpace` | nothing | I/O space is never mapped. |
| `KeBoostPriorityThread`, `KeSetDisableBoostThread` | 0 | The scheduler has no priority boosts. |
| `KeEnterCriticalRegion`, `KeLeaveCriticalRegion` | nothing | APCs are delivered only in alertable waits, never into a region. |
| `KeSaveFloatingPointState`, `KeRestoreFloatingPointState` | success | A thread's FPU state stays as it is across kernel calls. |
| `XcCryptService`, `XcUpdateCrypto` | 0, logged | No replaceable crypto vector. |
| `HalReadWritePCISpace` | reads zeros, writes ignored, logged | The PCI devices are emulated by their registers, not their config space. |
| `IoSynchronousDeviceIoControlRequest` | zeros and success, logged | No device objects behind it; no title in the census sends one at boot. |
| `NtDeviceIoControlFile`, `NtFsControlFile` | known codes answered; any other fails (invalid device request), logged once | The known ones are what titles send: the disk's geometry and partition info, the DVD drive's SCSI pass-through (the Xbox security page), and a format's volume lock, unlock and dismount. |
| `IofCallDriver`, `IoSynchronousFsdRequest`, `IoStartPacket`, `IoStartNextPacket` | dispatch to a guest driver's `MajorFunction`/`DriverStartIo`; no routine gives `STATUS_INVALID_DEVICE_REQUEST` | The built-in disc and hard disk are handled by `Nt*File`; these exports serve drivers the title itself creates with IoCreateDevice. |
| `DbgBreakPointWithStatus` | logged, execution continues | No kernel debugger is attached to break into. |
| `DbgLoadImageSymbols`, `DbgUnLoadImageSymbols` | name and base logged | Only a kernel debugger uses the symbols. |
| `DbgPrompt` | prompt logged, empty answer | No debugger to type a response. |
| `KeReleaseSemaphore` past its limit | not released, logged once | The Xbox kernel raises STATUS_SEMAPHORE_LIMIT_EXCEEDED. |
| `FscInvalidateIdleBlocks` | nothing | The host's page cache backs the disc; there is no separate idle-block cache to flush. |
| `IoDismountVolume` | success, logged | The built-in disc and hard disk have no mounted-volume state; a title's own device gets the status its driver expects. |
| `HalRequestSoftwareInterrupt` | readies the scheduler when a DPC is queued | The software-interrupt path is the DPC queue; a request with no queued DPC has no handler to run. |
| `HalClearSoftwareInterrupt` | drops the dispatch hint | Already-queued DPCs still run, as on NT where the request and the DPC queue are separate. |
| `HalWriteSMCScratchRegister` | ignored, logged once | There is no SMC; the scratch byte has no effect on this host. |
| `KeSetEventBoostPriority` | sets the event, no priority boost | The scheduler has no priority boosts (`KeBoostPriorityThread` is the same boundary). |
| `MmDbgWriteCheck` | returns the address if mapped and records its physical page in Opaque | Guest memory has no per-page write protection here, so no PTE is opened, only reported. |
| `MmDbgReleaseAddress` | nothing | `MmDbgWriteCheck` changed no protection, so there is nothing to put back. |
| `RtlEnterCriticalSectionAndRegion`, `RtlLeaveCriticalSectionAndRegion` | the section's enter/leave; the region is a no-op | APCs are delivered only in alertable waits, never into a region. |
