package com.daw.ui.studio

import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import com.daw.ui.components.VoiceClipRequest
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.isActive

/** Owns the acceptance gate for analysis that will be written to project.json. */
internal class ProjectVoiceAnalysis(
    private val projects: ProjectOperationCoordinator,
    private val analyzer: suspend (VoiceClipRequest) -> VoiceAnalysisUi?,
) {
    class Run internal constructor(internal val clip: VoiceClipRequest)

    private var pending by mutableStateOf<Run?>(null)
    private var released = false

    fun start(clip: ClipUi): Run? {
        val path = clip.wavPath?.takeIf { it.isNotBlank() } ?: return null
        if (released) return null
        return Run(VoiceClipRequest(
            clipId = clip.id.toString(),
            wavPath = path,
            trimStartFrames = clip.trimStartFrames,
            lengthFrames = clip.lengthFrames,
            projectId = projects.activeProjectId,
            projectGeneration = projects.generation,
        )).also { pending = it }
    }

    fun isRunning(clips: List<ClipUi>): Boolean =
        pending?.let { isCurrent(it, clips) } == true

    suspend fun analyze(
        run: Run,
        clips: () -> List<ClipUi>,
        publish: (VoiceAnalysisUi?) -> Unit,
        autosave: () -> Unit,
    ) {
        try {
            val result = analyzer(run.clip)
            projects.edit(run.clip.projectGeneration) {
                if (!currentCoroutineContext().isActive || !isCurrent(run, clips())) return@edit
                publish(result?.copy(clipId = run.clip.clipId))
                if (result != null) autosave()
            }
        } finally {
            if (pending === run) pending = null
        }
    }

    fun invalidate() {
        pending = null
    }

    fun release() {
        released = true
        invalidate()
    }

    private fun isCurrent(run: Run, clips: List<ClipUi>): Boolean {
        val request = run.clip
        return pending === run && projects.isCurrent(request.projectId, request.projectGeneration) &&
            clips.any {
                it.id.toString() == request.clipId && it.wavPath == request.wavPath &&
                    it.trimStartFrames == request.trimStartFrames && it.lengthFrames == request.lengthFrames
            }
    }
}
