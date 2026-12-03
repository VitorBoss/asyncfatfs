// Delayed interrupt emulation: starting never moves data; only a later poll
// observes completion. Buffer pointers must therefore outlive the starting call.
static sdcardSpiWorkspace_t asyncWorkspace;
static const uint8_t *asyncTransmit;
static uint8_t *asyncReceive;
static uint16_t asyncCount;
static unsigned asyncDelay;
static bool asyncStall;
static bool asyncError;
static unsigned asyncStarts;
static unsigned asyncCompletions;
#ifdef AFATFS_DEBUG
static sdcardSpiFinishTrace_t asyncFinish;
#endif

sdcardSpiWorkspace_t *sdcardSpi_workspace(void)
{
    return &asyncWorkspace;
}

bool sdcardSpi_startTransfer(const uint8_t *transmit, uint8_t *receive, uint16_t count)
{
    assert(!asyncCount && count);
    asyncTransmit = transmit;
    asyncReceive = receive;
    asyncCount = count;
    asyncWorkspace.normalizeWithCrc = asyncWorkspace.normalizeWithCrc && !transmit && receive &&
        !(count % sizeof(uint16_t)) && !(reinterpret_cast<uintptr_t>(receive) % alignof(uint16_t));
    asyncDelay = 2;
    asyncStarts++;
    return true;
}

int sdcardSpi_transferStatus(void)
{
    if (asyncError) {
        return -1;
    }
    if (asyncStall || asyncDelay--) {
        return 0;
    }
    assert(asyncCount);
    for (unsigned index = 0; index < asyncCount; index++) {
        uint8_t value = mockCard.transfer(asyncTransmit ? asyncTransmit[index] : 0xFF);
        if (asyncReceive) {
            asyncReceive[index] = value;
        }
    }
    benchmarkClock += asyncCount;
    if (asyncWorkspace.normalizeWithCrc) {
        // Model the actual 16-bit DR memory order. Production performs this
        // conversion in hardware; only the driver may normalize these bytes.
        for (unsigned index = 0; index < asyncCount; index += sizeof(uint16_t)) {
            uint8_t first = asyncReceive[index];
            asyncReceive[index] = asyncReceive[index + 1];
            asyncReceive[index + 1] = first;
        }
    }
#ifdef AFATFS_DEBUG
    if (asyncReceive && !asyncTransmit && asyncCount > 1) {
        if (!asyncWorkspace.normalizeWithCrc) {
            asyncFinish.normalizeUs++;
        }
        asyncFinish.restoreUs++;
        asyncFinish.finalizeUs += 3;
        benchmarkClock += 3;
    }
#endif
    asyncCount = 0;
    asyncCompletions++;
    return 1;
}

void sdcardSpi_abortTransfer(void)
{
    asyncCount = 0;
    asyncDelay = 0;
    asyncStall = false;
    asyncError = false;
    asyncWorkspace.normalizeWithCrc = false;
    asyncWorkspace.busAcquired = false;
}

#ifdef AFATFS_DEBUG
static sdcardSpiFailure_t asyncFailure;

void sdcardSpi_captureFailure(uint8_t protocolState)
{
    if (!asyncFailure.recorded) {
        asyncFailure.recorded = true;
        asyncFailure.protocolState = protocolState;
    }
}

const sdcardSpiFailure_t *sdcardSpi_getFailure(void)
{
    return &asyncFailure;
}

uint32_t sdcardSpi_transferElapsed(void)
{
    return 1;
}

uint32_t sdcardSpi_interruptCount(void)
{
    return asyncCompletions;
}

const sdcardSpiFinishTrace_t *sdcardSpi_finishTrace(void)
{
    return &asyncFinish;
}
#endif
