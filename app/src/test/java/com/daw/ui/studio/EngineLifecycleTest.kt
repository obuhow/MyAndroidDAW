package com.daw.ui.studio

import java.util.concurrent.CountDownLatch
import java.util.concurrent.CyclicBarrier
import java.util.concurrent.Executors
import java.util.concurrent.LinkedBlockingQueue
import java.util.concurrent.TimeUnit.SECONDS
import java.util.concurrent.atomic.AtomicInteger
import kotlin.coroutines.CoroutineContext
import kotlinx.coroutines.CoroutineDispatcher
import kotlinx.coroutines.CoroutineStart
import kotlinx.coroutines.launch
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class EngineLifecycleTest {
    private class QueueDispatcher : CoroutineDispatcher() {
        private val queue = LinkedBlockingQueue<Runnable>()
        override fun dispatch(context: CoroutineContext, block: Runnable) {
            queue.add(block)
        }

        fun runNext() = checkNotNull(queue.poll(5, SECONDS)).run()
        fun isIdle() = queue.isEmpty()
    }

    private class FakeNative(
        private val createResult: () -> Long = { 73L },
        private val beforeReturn: () -> Unit = {},
    ) {
        val creates = AtomicInteger()
        val commands = AtomicInteger()
        val created = LinkedBlockingQueue<Long>()
        val destroyed = LinkedBlockingQueue<Long>()
        val worker = QueueDispatcher()
        val lifecycle = EngineLifecycle(
            create = {
                creates.incrementAndGet()
                createResult().also {
                    if (it != 0L) created.add(it)
                    beforeReturn()
                }
            },
            destroy = { destroyed.add(it) },
            dispatcher = worker,
        )

        fun command() = lifecycle.runReady { commands.incrementAndGet(); it }

        fun assertOwnership(expected: List<Long>) {
            assertEquals(expected, created.toList())
            assertEquals(expected, destroyed.toList())
            assertTrue(worker.isIdle())
            assertEquals(EngineState.Closed, lifecycle.state.value)
            assertEquals(0L, lifecycle.readyToken())
        }

        fun closeReady() {
            lifecycle.release()
            worker.runNext()
            assertOwnership(listOf(73L))
        }
    }

    private suspend fun FakeNative.initialize() = kotlinx.coroutines.coroutineScope {
        val job = launch(start = CoroutineStart.UNDISPATCHED) { lifecycle.initialize() }
        worker.runNext()
        job.join()
    }

    @Test fun successfulCreationBecomesReady() = runBlocking {
        val native = FakeNative()
        assertEquals(EngineState.Initializing, native.lifecycle.state.value)
        native.initialize()
        assertEquals(EngineState.Ready, native.lifecycle.state.value)
        assertEquals(73L, native.command())
        assertEquals(1, native.commands.get())
        assertEquals(1, native.creates.get())
        assertTrue(native.destroyed.isEmpty())
        native.closeReady()
    }

    @Test fun zeroTokenBecomesError() = runBlocking {
        val native = FakeNative(createResult = { 0L })
        native.initialize()
        assertTrue(native.lifecycle.state.value is EngineState.Error)
        assertNull(native.command())
        assertEquals(1, native.creates.get())
        native.lifecycle.release()
        native.assertOwnership(emptyList())
    }

    @Test fun creationExceptionBecomesError() = runBlocking {
        val native = FakeNative(createResult = { throw IllegalStateException("backend failed") })
        native.initialize()
        assertEquals(EngineState.Error("backend failed"), native.lifecycle.state.value)
        assertEquals(1, native.creates.get())
        native.lifecycle.release()
        native.assertOwnership(emptyList())
    }

    @Test fun releaseBeforeWorkerStartsSkipsCreation() = runBlocking {
        val native = FakeNative()
        val job = launch(start = CoroutineStart.UNDISPATCHED) { native.lifecycle.initialize() }
        native.lifecycle.release()
        native.worker.runNext()
        job.join()
        assertEquals(0, native.creates.get())
        native.assertOwnership(emptyList())
    }

    @Test fun creationCompletingAfterReleaseDestroysUnclaimedToken() = closeDuringCreation(cancel = false)

    @Test fun cancellationAfterNativeCreationDestroysUnclaimedToken() = closeDuringCreation(cancel = true)

    private fun closeDuringCreation(cancel: Boolean) = runBlocking {
        val tokenCreated = CountDownLatch(1)
        val canReturn = CountDownLatch(1)
        val native = FakeNative(beforeReturn = {
            tokenCreated.countDown()
            check(canReturn.await(5, SECONDS))
        })
        val executor = Executors.newSingleThreadExecutor()
        val job = launch(start = CoroutineStart.UNDISPATCHED) { native.lifecycle.initialize() }
        val worker = executor.submit { native.worker.runNext() }
        try {
            assertTrue(tokenCreated.await(5, SECONDS))
            assertEquals(EngineState.Initializing, native.lifecycle.state.value)
            if (cancel) job.cancel() else native.lifecycle.release()
            canReturn.countDown()
            worker.get(5, SECONDS)
            job.join()
            assertEquals(1, native.creates.get())
            native.assertOwnership(listOf(73L))
        } finally {
            canReturn.countDown()
            executor.shutdown()
        }
    }

    @Test fun cancellationBeforeReturnToCallerReleasesTransferredToken() = runBlocking {
        val caller = QueueDispatcher()
        val native = FakeNative()
        val job = launch(caller, start = CoroutineStart.UNDISPATCHED) { native.lifecycle.initialize() }
        native.worker.runNext()
        assertEquals(EngineState.Ready, native.lifecycle.state.value)
        job.cancel()
        caller.runNext()
        job.join()
        assertEquals(1, native.creates.get())
        native.worker.runNext()
        native.assertOwnership(listOf(73L))
    }

    @Test fun repeatedReleaseDestroysOnlyOnce() = runBlocking {
        val native = FakeNative()
        native.initialize()
        native.lifecycle.release()
        native.lifecycle.release()
        assertEquals(EngineState.Closed, native.lifecycle.state.value)
        assertTrue(native.destroyed.isEmpty())
        native.worker.runNext()
        native.assertOwnership(listOf(73L))
    }

    @Test fun concurrentReleaseDestroysOnlyOnce() = runBlocking {
        val native = FakeNative()
        native.initialize()
        val start = CyclicBarrier(2)
        val executor = Executors.newFixedThreadPool(2)
        try {
            val callers = List(2) {
                executor.submit {
                    start.await(5, SECONDS)
                    native.lifecycle.release()
                }
            }
            callers.forEach { it.get(5, SECONDS) }
            native.worker.runNext()
            native.assertOwnership(listOf(73L))
        } finally {
            executor.shutdown()
        }
    }

    @Test fun commandBeforeReadyDoesNotReachNative() = runBlocking {
        val native = FakeNative()
        assertNull(native.command())
        assertEquals(0, native.commands.get())
        assertEquals(EngineState.Initializing, native.lifecycle.state.value)
        native.initialize()
        native.closeReady()
    }

    @Test fun commandAfterCloseDoesNotReachNative() = runBlocking {
        val native = FakeNative()
        native.initialize()
        native.lifecycle.release()
        assertNull(native.command())
        assertEquals(0, native.commands.get())
        native.worker.runNext()
        native.assertOwnership(listOf(73L))
    }

    @Test fun operationCompletingAfterCloseCannotPublish() = runBlocking {
        val native = FakeNative()
        native.initialize()
        val started = CountDownLatch(1)
        val finish = CountDownLatch(1)
        val published = AtomicInteger()
        val executor = Executors.newSingleThreadExecutor()
        try {
            val result = executor.submit<Int?> {
                native.lifecycle.runReady {
                    native.commands.incrementAndGet()
                    started.countDown()
                    check(finish.await(5, SECONDS))
                    assertFalse(native.lifecycle.publish { published.incrementAndGet() })
                    42
                }
            }
            assertTrue(started.await(5, SECONDS))
            native.closeReady()
            finish.countDown()
            assertNull(result.get(5, SECONDS))
            assertEquals(1, native.commands.get())
            assertEquals(0, published.get())
        } finally {
            finish.countDown()
            executor.shutdown()
        }
    }
}
