// Debug-only hardware progress. ISR writers publish bounded immutable records;
// the foreground never prints, polls or changes I/O from an IRQ observer.
#ifdef AFATFS_DEBUG
static struct {
    const void *volatile instance;
    volatile uint32_t startedUs;
    volatile uint32_t omitted;
    volatile uint32_t milestones[3];
    volatile uint16_t count;
    volatile uint8_t valid;
    volatile bool writing : 1;
    volatile bool active : 1;
#if ASYNCFATFS_SDIO_IRQ_CAPACITY > 0
    sdioHardwareSample_t events[ASYNCFATFS_SDIO_IRQ_CAPACITY];
#endif
} hardwareIrqs;

static uint32_t traceLockIrqs()
{
#if defined(__arm__) || defined(__thumb__)
    uint32_t previous = __get_PRIMASK();
    __disable_irq();
    return previous;
#else
    return 0;
#endif
}

static void traceUnlockIrqs(uint32_t previous)
{
#if defined(__arm__) || defined(__thumb__)
    __set_PRIMASK(previous);
#else
    (void)previous;
#endif
}

static void traceHardwareIrq(const void *instance, uint8_t kind, const sd_debug_snapshot_t *snapshot)
{
    if (!hardwareIrqs.active || instance != hardwareIrqs.instance || !snapshot) {
        return;
    }
    uint32_t elapsed = micros() - hardwareIrqs.startedUs;
    uint32_t previous = traceLockIrqs();
    if (!hardwareIrqs.active || instance != hardwareIrqs.instance) {
        traceUnlockIrqs(previous);
        return;
    }
    bool dmaEnter = hardwareIrqs.writing ? kind == SD_DEBUG_DMA_TX_ENTER : kind == SD_DEBUG_DMA_RX_ENTER;
    uint8_t tcFlag = hardwareIrqs.writing ? SD_DEBUG_DMA_TX_TC : SD_DEBUG_DMA_RX_TC;
    bool observed[3] = {
        dmaEnter && (snapshot->dmaTcFlags & tcFlag) != 0,
        kind == SD_DEBUG_SD_IRQ_ENTER && snapshot->dataEnd,
        (kind == SD_DEBUG_SD_IRQ_EXIT || kind == SD_DEBUG_DMA_RX_EXIT || kind == SD_DEBUG_DMA_TX_EXIT) && !snapshot->halBusy
    };
    for (unsigned index = 0; index < 3; index++) {
        uint8_t mask = static_cast<uint8_t>(1U << index);
        if (observed[index] && !(hardwareIrqs.valid & mask)) {
            hardwareIrqs.milestones[index] = elapsed;
            hardwareIrqs.valid |= mask;
        }
    }
#if ASYNCFATFS_SDIO_IRQ_CAPACITY > 0
    if (hardwareIrqs.count < ASYNCFATFS_SDIO_IRQ_CAPACITY) {
        auto &entry = hardwareIrqs.events[hardwareIrqs.count];
        entry.elapsedUs = elapsed;
        entry.hardware = *snapshot;
        entry.kind = kind;
        hardwareIrqs.count++;
    } else
#endif
    {
        hardwareIrqs.omitted++;
    }
    traceUnlockIrqs(previous);
}

static void traceArmHardware(uint32_t began, bool writeRequest, uint32_t totalBytes)
{
    uint32_t previous = traceLockIrqs();
    hardwareIrqs.active = false;
    hardwareIrqs.count = 0;
    hardwareIrqs.valid = 0;
    hardwareIrqs.omitted = 0;
    for (unsigned index = 0; index < 3; index++) {
        hardwareIrqs.milestones[index] = 0;
    }
    hardwareIrqs.startedUs = began;
    hardwareIrqs.writing = writeRequest;
    hardwareIrqs.instance = device ? device->getHandle()->Instance : nullptr;
#if defined(HAL_MMC_MODULE_ENABLED)
    if (device && mmcMedia) {
        hardwareIrqs.instance = device->getMMCHandle()->Instance;
    }
#endif
    hardwareIrqs.active = study.active;
    traceUnlockIrqs(previous);
    if (study.active) {
        study.hardware = {};
        study.hardware.ordinal = study.pass.finishedSessions;
        study.hardware.plannedBytes = totalBytes;
        study.hardware.recorded = true;
        study.hardware.writing = writeRequest;
        study.lastHardwareSample = began;
    }
}

static void traceCopyIrqs(sdioHardwareTrace_t *trace, bool disarm)
{
    uint32_t previous = traceLockIrqs();
    if (disarm) {
        hardwareIrqs.active = false;
    }
    uint16_t count = hardwareIrqs.count;
    trace->irqCount = count;
    trace->omittedIrqs = hardwareIrqs.omitted;
    uint8_t valid = hardwareIrqs.valid;
    trace->dmaTcIrqUs = hardwareIrqs.milestones[0];
    trace->dataEndIrqUs = hardwareIrqs.milestones[1];
    trace->halReadyIrqUs = hardwareIrqs.milestones[2];
    traceUnlockIrqs(previous);
    trace->dmaTcObserved = (valid & 1U) != 0;
    trace->dataEndObserved = (valid & 2U) != 0;
    trace->halReadyObserved = (valid & 4U) != 0;
#if ASYNCFATFS_SDIO_IRQ_CAPACITY > 0
    for (uint16_t index = 0; index < count; index++) {
        trace->irqs[index] = hardwareIrqs.events[index];
    }
#endif
}

static void traceProgress(uint32_t now, bool force)
{
    if (!study.active || !study.open || !device) {
        return;
    }
    sd_debug_snapshot_t snapshot;
    if (!device->getProgress(snapshot)) {
        return;
    }
    auto &trace = study.hardware;
    uint32_t elapsed = now - study.sessionStarted;
    bool milestone = false;
    if (!snapshot.dataRemaining && !trace.dataCountZeroObserved) {
        trace.dataCountZeroUs = elapsed;
        trace.dataCountZeroObserved = true;
        milestone = true;
    }
    uint32_t transferredBytes;
    uint32_t remainingBytes;
    bool progressValid = sd_debug_dma_progress(&snapshot, trace.writing, trace.plannedBytes,
        &transferredBytes, &remainingBytes);
    if (progressValid && !remainingBytes && !trace.dmaPayloadCompleteObserved) {
        trace.dmaPayloadCompleteUs = elapsed;
        trace.dmaPayloadCompleteObserved = true;
        milestone = true;
    }
    if (!force && !milestone && now - study.lastHardwareSample < ASYNCFATFS_SDIO_PROGRESS_INTERVAL_US) {
        return;
    }
    study.lastHardwareSample = now;
#if ASYNCFATFS_SDIO_PROGRESS_CAPACITY > 0
    unsigned selected = trace.sampleCount;
    if (selected >= ASYNCFATFS_SDIO_PROGRESS_CAPACITY) {
        // Preserve the initial state and the most recent states, including end.
        selected = ASYNCFATFS_SDIO_PROGRESS_CAPACITY - 1;
        if (ASYNCFATFS_SDIO_PROGRESS_CAPACITY > 1) {
            for (unsigned index = 1; index < selected; index++) {
                trace.samples[index] = trace.samples[index + 1];
            }
        }
        trace.omittedSamples++;
    } else {
        trace.sampleCount++;
    }
    trace.samples[selected].elapsedUs = elapsed;
    trace.samples[selected].hardware = snapshot;
    trace.samples[selected].kind = SD_DEBUG_POLL;
#else
    trace.omittedSamples++;
#endif
}
#endif
