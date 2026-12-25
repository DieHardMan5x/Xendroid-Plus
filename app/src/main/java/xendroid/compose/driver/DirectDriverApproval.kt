package xendroid.compose.driver

import java.io.File
import java.nio.file.Files
import java.nio.file.StandardCopyOption

/**
 * The pass of the direct route (`vulkan_mali_direct_icd`), in a file beside the driver library
 * because the core reads it too before it opens that library without the Android loader:
 * `v1 <size> <mtime in seconds> <kernel release>\n`. No file, or anything else in it, is no pass.
 */
object DirectDriverApproval {
    const val SUFFIX = ".direct_ok"

    fun fileFor(library: File) = File(library.path + SUFFIX)

    /** `uname().release`, as the core reads it. */
    fun kernelRelease(): String? = System.getProperty("os.version")

    fun line(size: Long, mtimeSeconds: Long, kernel: String) = "v1 $size $mtimeSeconds $kernel\n"

    /** The line for [library] as it is now; null without the library or the kernel's release. */
    fun lineFor(library: File, kernel: String? = kernelRelease()): String? =
        if (kernel.isNullOrEmpty() || !library.isFile) null
        else line(library.length(), library.lastModified() / 1000, kernel)

    fun isApproved(library: File, kernel: String? = kernelRelease()): Boolean {
        val expected = lineFor(library, kernel)?.toByteArray(Charsets.US_ASCII) ?: return false
        return runCatching {
            val file = fileFor(library)
            file.length() == expected.size.toLong() && file.readBytes().contentEquals(expected)
        }.getOrDefault(false)
    }

    /** Only after a frame of [library], opened without the loader, was seen on the screen. */
    fun approve(library: File, kernel: String? = kernelRelease()): Boolean {
        val line = lineFor(library, kernel) ?: return false
        val target = fileFor(library).absoluteFile
        return runCatching {
            // Renamed into place: the core never reads half a line.
            val temporary = File.createTempFile(".direct-", ".tmp", target.parentFile)
            try {
                temporary.writeText(line, Charsets.US_ASCII)
                Files.move(temporary.toPath(), target.toPath(),
                    StandardCopyOption.ATOMIC_MOVE, StandardCopyOption.REPLACE_EXISTING)
            } finally {
                temporary.delete()
            }
        }.isSuccess
    }

    /** False when a pass is still there. */
    fun revoke(library: File): Boolean {
        val file = fileFor(library)
        file.delete()
        return !file.exists()
    }
}
