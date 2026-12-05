// SDIO-native transport report. Included after the filesystem diagnostics.
static const __FlashStringHelper *sdioEndName(unsigned ending)
{
    switch (ending) {
        case SDIO_TRACE_COMPLETE: return F("complete");
        case SDIO_TRACE_START_ERROR: return F("start_error");
        case SDIO_TRACE_IO_ERROR: return F("io_error");
        case SDIO_TRACE_TIMEOUT: return F("timeout");
        case SDIO_TRACE_ABORTED: return F("aborted");
        default: return F("open");
    }
}

#if defined(AFATFS_DEBUG) && defined(AFATFS_DEBUG_VERBOSE)
static void printSdioFailure()
{
    const sdioFailureTrace_t *failure = sdcard_sdioFailureGet();
    if (!failure->recorded) {
        return;
    }
    Serial.print(F("SDIO first failure: reason="));
    Serial.print(failure->reason == SDIO_TRACE_OPEN ? F("initialization") : sdioEndName(failure->reason));
    Serial.print(F(", write="));
    Serial.print(failure->writing);
    Serial.print(F(", sector="));
    Serial.print(failure->firstBlock);
    Serial.print(F(", blocks="));
    Serial.print(failure->blocks);
    Serial.print(F(", hal_error="));
    Serial.print(failure->error);
    Serial.print(F(", hal_state="));
    Serial.println(failure->halState);
    if (failure->registersValid) {
        Serial.print(F("SDIO registers (decimal): STA="));
        Serial.print(failure->status);
        Serial.print(F(", CLKCR="));
        Serial.print(failure->clockControl);
        Serial.print(F(", DCOUNT="));
        Serial.print(failure->dataRemaining);
        Serial.print(F(", CMD="));
        Serial.print(failure->command);
        Serial.print(F(", ARG="));
        Serial.print(failure->argument);
        for (unsigned index = 0; index < 4; index++) {
            Serial.print(F(", RESP"));
            Serial.print(index + 1);
            Serial.print('=');
            Serial.print(failure->response[index]);
        }
        Serial.println();
    }
}

#endif

static void printSdioSession(const sdioSessionTrace_t &entry, uint32_t index)
{
    Serial.print(F("SDIO session="));
    Serial.print(index);
    Serial.print(F(", CMD"));
    Serial.print(entry.command);
    Serial.print(F(", first="));
    Serial.print(entry.firstBlock);
    Serial.print(F(", planned="));
    Serial.print(entry.plannedBlocks);
    Serial.print(F(", confirmed="));
    Serial.print(entry.confirmedBlocks);
    Serial.print(F(", submit_us="));
    Serial.print(entry.submitUs);
    Serial.print(F(", dma_wait_observed_us="));
    Serial.print(entry.dmaWaitUs);
    Serial.print(F(", card_wait_observed_us="));
    Serial.print(entry.cardWaitUs);
    Serial.print(F(", poll_cpu_us="));
    Serial.print(entry.pollUs);
    Serial.print(F(", elapsed_us="));
    Serial.print(entry.elapsedUs);
    Serial.print(F(", carried="));
    Serial.print(entry.carried);
    Serial.print(F(", end="));
    Serial.print(sdioEndName(entry.end));
    Serial.print(F(", error="));
    Serial.print(entry.error);
    Serial.print(F(", start_us="));
    Serial.print(entry.startedUs);
    Serial.print(F(", data_ready_observed="));
    Serial.print(entry.dataReadyObserved);
    Serial.print(F(", data_ready_us="));
    Serial.print(entry.dataReadyUs);
    Serial.print(F(", longest_poll_gap_us="));
    Serial.print(entry.maximumPollGapUs);
    Serial.print(F(", longest_backend_poll_us="));
    Serial.println(entry.maximumPollUs);
    if (entry.slowSampleRecorded) {
        Serial.print(F("SDIO slow snapshot: session="));
        Serial.print(index);
        Serial.print(F(", observed_at_us="));
        Serial.print(entry.slowSampleUs);
        Serial.print(F(", hal_state="));
        Serial.print(entry.slowHalState);
        Serial.print(F(", STA="));
        Serial.print(entry.slowStatus);
        Serial.print(F(", DCOUNT="));
        Serial.println(entry.slowDataRemaining);
    }
}

#if ASYNCFATFS_SDIO_PROGRESS_CAPACITY > 0 || ASYNCFATFS_SDIO_IRQ_CAPACITY > 0
static const __FlashStringHelper *sdioHardwareEventName(uint8_t kind)
{
    switch (kind) {
        case SD_DEBUG_SD_IRQ_ENTER: return F("sd_irq_enter");
        case SD_DEBUG_SD_IRQ_EXIT: return F("sd_irq_exit");
        case SD_DEBUG_DMA_RX_ENTER: return F("dma_rx_enter");
        case SD_DEBUG_DMA_RX_EXIT: return F("dma_rx_exit");
        case SD_DEBUG_DMA_TX_ENTER: return F("dma_tx_enter");
        case SD_DEBUG_DMA_TX_EXIT: return F("dma_tx_exit");
        default: return F("poll");
    }
}

static void printSdioCounter(uint32_t value)
{
    if (value == SD_DEBUG_COUNTER_UNAVAILABLE) {
        Serial.print(F("unavailable"));
    } else {
        Serial.print(value);
    }
}

static void printSdioHardwareSample(const sdioHardwareSample_t &entry, const sdioHardwareTrace_t &trace)
{
    Serial.print(F("SDIO progress: session="));
    Serial.print(trace.ordinal);
    Serial.print(F(", t_us="));
    Serial.print(entry.elapsedUs);
    Serial.print(F(", event="));
    Serial.print(sdioHardwareEventName(entry.kind));
    Serial.print(F(", DCOUNT="));
    Serial.print(entry.hardware.dataRemaining);
    Serial.print(F(", dat0_valid="));
    Serial.print(entry.hardware.dat0Valid);
    Serial.print(F(", dat0="));
    if (entry.hardware.dat0Valid) {
        Serial.print(entry.hardware.dat0High ? 1 : 0);
    } else {
        Serial.print(F("unavailable"));
    }
    Serial.print(F(", dma_rx_counter_raw="));
    printSdioCounter(entry.hardware.dmaRxCounter);
    Serial.print(F(", dma_tx_counter_raw="));
    printSdioCounter(entry.hardware.dmaTxCounter);
    Serial.print(F(", dma_direction="));
    Serial.print(trace.writing ? F("tx") : F("rx"));
    Serial.print(F(", dma_flow="));
    bool peripheralFlow = trace.writing ? entry.hardware.dmaTxPeripheralFlow : entry.hardware.dmaRxPeripheralFlow;
    Serial.print(!entry.hardware.externalDma ? F("unavailable") : peripheralFlow ? F("peripheral") : F("dma"));
    uint32_t transferredBytes;
    uint32_t remainingBytes;
    bool progressValid = sd_debug_dma_progress(&entry.hardware, trace.writing, trace.plannedBytes,
        &transferredBytes, &remainingBytes);
    Serial.print(F(", dma_progress_valid="));
    Serial.print(progressValid);
    Serial.print(F(", dma_bytes_total="));
    Serial.print(trace.plannedBytes);
    Serial.print(F(", dma_bytes_transferred="));
    printSdioCounter(progressValid ? transferredBytes : SD_DEBUG_COUNTER_UNAVAILABLE);
    Serial.print(F(", dma_bytes_remaining="));
    printSdioCounter(progressValid ? remainingBytes : SD_DEBUG_COUNTER_UNAVAILABLE);
    Serial.print(F(", dma_rx_state="));
    Serial.print(entry.hardware.dmaRxState);
    Serial.print(F(", dma_tx_state="));
    Serial.print(entry.hardware.dmaTxState);
    Serial.print(F(", tc_flags="));
    Serial.print(entry.hardware.dmaTcFlags);
    Serial.print(F(", hal_state="));
    Serial.print(entry.hardware.halState);
    Serial.print(F(", hal_busy="));
    Serial.print(entry.hardware.halBusy);
    Serial.print(F(", STA="));
    Serial.println(entry.hardware.status);
}

#endif

static void printSdioHardware(const sdioHardwareTrace_t &hardware, const __FlashStringHelper *scope)
{
    if (!hardware.recorded) {
        return;
    }
    Serial.print(F("SDIO hardware timeline: scope="));
    Serial.print(scope);
    Serial.print(F(", session="));
    Serial.print(hardware.ordinal);
    Serial.print(F(", dcount_zero_observed="));
    Serial.print(hardware.dataCountZeroObserved);
    Serial.print(F(", dcount_zero_us="));
    Serial.print(hardware.dataCountZeroUs);
    Serial.print(F(", dma_payload_complete_observed="));
    Serial.print(hardware.dmaPayloadCompleteObserved);
    Serial.print(F(", dma_payload_complete_us="));
    Serial.print(hardware.dmaPayloadCompleteUs);
    Serial.print(F(", dma_tc_irq_observed="));
    Serial.print(hardware.dmaTcObserved);
    Serial.print(F(", dma_tc_irq_us="));
    Serial.print(hardware.dmaTcIrqUs);
    Serial.print(F(", dataend_irq_observed="));
    Serial.print(hardware.dataEndObserved);
    Serial.print(F(", dataend_irq_us="));
    Serial.print(hardware.dataEndIrqUs);
    Serial.print(F(", hal_ready_irq_observed="));
    Serial.print(hardware.halReadyObserved);
    Serial.print(F(", hal_ready_irq_us="));
    Serial.print(hardware.halReadyIrqUs);
    Serial.print(F(", omitted_samples="));
    Serial.print(hardware.omittedSamples);
    Serial.print(F(", omitted_irqs="));
    Serial.println(hardware.omittedIrqs);
#if ASYNCFATFS_SDIO_PROGRESS_CAPACITY > 0
    for (uint16_t index = 0; index < hardware.sampleCount; index++) {
        printSdioHardwareSample(hardware.samples[index], hardware);
    }
#endif
#if ASYNCFATFS_SDIO_IRQ_CAPACITY > 0
    for (uint16_t index = 0; index < hardware.irqCount; index++) {
        printSdioHardwareSample(hardware.irqs[index], hardware);
    }
#endif
}

static void printSdioPeak(const sdioTrace_t *trace)
{
    if (trace->finishedSessions) {
        Serial.println(F("SDIO slowest session (whole pass, independent of initial record capacity):"));
        printSdioSession(trace->slowestSession, trace->slowestSession.ordinal);
        printSdioHardware(trace->slowestHardware, F("slowest"));
    }
    const sdioRequestTrace_t *request = &trace->peakRequest;
    if (!request->recorded) {
        return;
    }
    Serial.print(F("SDIO peak request: index="));
    Serial.print(request->index);
    Serial.print(F(", offset="));
    Serial.print(request->offset);
    Serial.print(F(", request_us="));
    Serial.print(request->elapsedUs);
    Serial.print(F(", window_us="));
    Serial.print(request->windowUs);
    Serial.print(F(", start_us="));
    Serial.print(request->startedUs);
    Serial.print(F(", submit_us="));
    Serial.print(request->submitUs);
    Serial.print(F(", dma_wait_observed_us="));
    Serial.print(request->dmaWaitUs);
    Serial.print(F(", card_wait_observed_us="));
    Serial.print(request->cardWaitUs);
    Serial.print(F(", poll_cpu_us="));
    Serial.print(request->pollUs);
    uint64_t accounted = static_cast<uint64_t>(request->submitUs) + request->dmaWaitUs +
        request->cardWaitUs + request->pollUs;
    Serial.print(F(", other_us="));
    Serial.print(request->windowUs >= accounted ? static_cast<uint32_t>(request->windowUs - accounted) : 0);
    Serial.print(F(", completed_sessions="));
    Serial.print(request->completedSessions);
    Serial.print(F(", open_at_start="));
    Serial.print(request->openAtStart);
    Serial.print(F(", open_at_end="));
    Serial.print(request->openAtEnd);
    Serial.print(F(", omitted_sessions="));
    Serial.println(request->omittedSessions);
    Serial.println(F("SDIO peak sessions: slowest completed in this request; whole-session times may extend before request."));
#if ASYNCFATFS_SDIO_PEAK_CAPACITY > 0
    for (uint16_t index = 0; index < request->sessionCount; index++) {
        printSdioSession(request->sessions[index], request->sessions[index].ordinal);
    }
#endif
    if (request->openAtEnd) {
        Serial.println(F("SDIO session still pending when peak request was accepted:"));
        printSdioSession(request->openSession, request->openSession.ordinal);
    }
    printSdioHardware(trace->peakHardware, F("peak"));
}

static void printSdioTrace()
{
    const sdioTrace_t *trace = sdcard_sdioTraceGet();
    Serial.print(trace->writePass ? F("Write SDIO commands:") : F("Read SDIO commands:"));
    static const uint8_t commands[] = {17, 18, 24, 25};
    for (unsigned index = 0; index < 4; index++) {
        Serial.print(F(" CMD"));
        Serial.print(commands[index]);
        Serial.print(F(" attempts/accepted="));
        Serial.print(trace->attempts[index]);
        Serial.print('/');
        Serial.print(trace->accepted[index]);
    }
    Serial.println();
    for (unsigned direction = 0; direction < 2; direction++) {
        Serial.print(direction ? F("SDIO write blocks: submitted=") : F("SDIO read blocks: submitted="));
        Serial.print(trace->submittedBlocks[direction]);
        Serial.print(F(", confirmed="));
        Serial.print(trace->confirmedBlocks[direction]);
        Serial.print(F(", failed="));
        Serial.print(trace->failedBlocks[direction]);
        Serial.print(F(", aborted="));
        Serial.println(trace->abortedBlocks[direction]);
    }
    Serial.print(F("SDIO time: submit_cpu_us="));
    Serial.print(trace->submitUs);
    Serial.print(F(", dma_wait_observed_us="));
    Serial.print(trace->dmaWaitUs);
    Serial.print(F(", card_wait_observed_us="));
    Serial.print(trace->cardWaitUs);
    Serial.print(F(", poll_cpu_us="));
    Serial.print(trace->pollUs);
    Serial.print(F(", elapsed_us="));
    Serial.print(trace->elapsedUs);
    uint64_t accounted = static_cast<uint64_t>(trace->submitUs) + trace->dmaWaitUs + trace->cardWaitUs + trace->pollUs;
    Serial.print(F(", other_us="));
    Serial.println(trace->elapsedUs >= accounted ? static_cast<uint32_t>(trace->elapsedUs - accounted) : 0);
    Serial.print(F("SDIO sessions: finished="));
    Serial.print(trace->finishedSessions);
    Serial.print(F(", aborted="));
    Serial.print(trace->abortedSessions);
    Serial.print(F(", carried="));
    Serial.print(trace->carriedSessions);
    Serial.print(F(", min/max_confirmed="));
    Serial.print(trace->minimumBlocks);
    Serial.print('/');
    Serial.print(trace->maximumBlocks);
    Serial.print(F(", dropped_records="));
    Serial.println(trace->droppedSessions);
    for (unsigned bucket = 0; bucket < SDIO_TRACE_EXACT_BLOCK_BINS + 2; bucket++) {
        if (trace->blockHistogram[bucket]) {
            Serial.print(F("SDIO distribution: confirmed_blocks="));
            Serial.print(bucket);
            if (bucket > SDIO_TRACE_EXACT_BLOCK_BINS) {
                Serial.print('+');
            }
            Serial.print(F(", sessions="));
            Serial.println(trace->blockHistogram[bucket]);
        }
    }
#if ASYNCFATFS_SDIO_TRACE_CAPACITY > 0
    for (uint16_t index = 0; index < trace->sessionCount; index++) {
        printSdioSession(trace->sessions[index], index);
    }
#endif
    if (trace->hasOpenSession) {
        printSdioSession(trace->openSession, trace->finishedSessions);
    }
    printSdioPeak(trace);
    Serial.println(F("SDIO times are foreground observations; stop and CRC are handled by HAL/hardware."));
}
