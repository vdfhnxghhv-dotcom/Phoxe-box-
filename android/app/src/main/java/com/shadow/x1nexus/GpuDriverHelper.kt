package com.shadow.x1nexus

import android.content.Context
import android.net.Uri
import android.os.Build
import android.util.Log
import org.json.JSONObject
import java.io.File
import java.io.FileInputStream
import java.io.FileOutputStream
import java.io.IOException
import java.util.zip.ZipFile

object GpuDriverHelper {
  private const val TAG = "GpuDriverHelper"
  private const val META_JSON = "meta.json"

  private lateinit var appContext: Context

  val driverInstallDir: String get() = appContext.filesDir.absolutePath + "/gpu_driver/"
  val driverStorageDir: String
    get() {
      val storageRoot = appContext.getExternalFilesDir(null) ?: appContext.filesDir
      return File(storageRoot, "gpu_drivers").absolutePath + File.separator
    }
  val hookLibDir: String get() = appContext.applicationInfo.nativeLibraryDir + "/"

  fun init(context: Context) {
    appContext = context.applicationContext
    File(driverInstallDir).mkdirs()
    File(driverStorageDir).mkdirs()
  }

  private fun pathExists(path: String): Boolean =
    runCatching { File(path).exists() }.getOrDefault(false)

  fun isAdrenoDevice(): Boolean = pathExists("/dev/kgsl-3d0")

  fun isMaliDevice(): Boolean =
    !isAdrenoDevice() &&
      (pathExists("/dev/mali0") ||
        pathExists("/dev/mali") ||
        pathExists("/sys/module/mali_kbase") ||
        pathExists("/sys/class/misc/mali0"))

  /**
   * Adrenotools' namespace loader is not KGSL-only: the custom driver path
   * only needs the Vulkan hook libraries. Adreno keeps its existing KGSL
   * features; Mali kbase is enabled as an experimental target. The Android
   * Vulkan loader itself is still the untouched fallback when no custom
   * driver is selected.
   */
  fun supportsCustomDriverLoading(): Boolean = isAdrenoDevice() || isMaliDevice()

  fun initializeDriver(customDriverName: String? = null): Boolean {
    val custom = customDriverName?.trim()?.takeIf { it.isNotEmpty() }
    if (custom == null && !isAdrenoDevice()) {
      Log.i(TAG, "GPU driver: system default Vulkan loader (no custom driver selected)")
      return true
    }
    val loaded = nativeInitializeDriver(hookLibDir, driverInstallDir, custom)
    if (!loaded) {
      Log.w(TAG, "GPU driver: ${custom ?: "system hooked loader"} failed; system default remains active")
    }
    return loaded
  }

  private fun isSafeLibraryName(name: String): Boolean {
    if (name.length !in 4..128 || !name.endsWith(".so") || name.startsWith(".")) return false
    return name.matches(Regex("[A-Za-z0-9._+-]+"))
  }

  /** The loaded .so must be a 64-bit little-endian AArch64 ELF. */
  private fun isArm64Elf(file: File): Boolean {
    if (!file.isFile) return false
    val h = ByteArray(20)
    try {
      FileInputStream(file).use { input ->
        if (input.read(h) != h.size) return false
      }
    } catch (e: IOException) {
      Log.e(TAG, "Failed to read driver library ${file.name}", e)
      return false
    }
    return h[0] == 0x7f.toByte() &&
      h[1] == 'E'.code.toByte() &&
      h[2] == 'L'.code.toByte() &&
      h[3] == 'F'.code.toByte() &&
      h[4] == 2.toByte() &&          // ELFCLASS64
      h[5] == 1.toByte() &&          // ELFDATA2LSB
      h[18] == 0xB7.toByte() && h[19] == 0.toByte() // EM_AARCH64
  }

  private fun findInstalledLibrary(): String? {
    val metaFile = File(driverInstallDir, META_JSON)
    if (!metaFile.isFile) {
      Log.e(TAG, "Installed driver has no meta.json")
      return null
    }
    val json = try {
      JSONObject(metaFile.readText())
    } catch (e: Exception) {
      Log.e(TAG, "Installed driver meta.json is invalid", e)
      return null
    }
    val declared = json.optionalString("libraryName")
    if (declared != null) {
      if (!isSafeLibraryName(declared)) {
        Log.e(TAG, "Driver libraryName is not a safe .so basename: $declared")
        return null
      }
      if (!File(driverInstallDir, declared).isFile) {
        Log.e(TAG, "Driver ZIP does not contain libraryName=$declared")
        return null
      }
      return declared
    }
    val onlySo = File(driverInstallDir).listFiles()
      ?.filter { it.isFile && !it.name.startsWith(".") && isSafeLibraryName(it.name) }
      ?: emptyList()
    if (onlySo.size == 1) {
      Log.i(TAG, "meta.json has no libraryName; using the only .so: ${onlySo[0].name}")
      return onlySo[0].name
    }
    Log.e(TAG, "meta.json has no libraryName and the install has ${onlySo.size} .so files")
    return null
  }

  fun installDriverFromUri(context: Context, uri: Uri): Boolean {
    init(context)

    val tmpFile = File(driverStorageDir, "driver_tmp.zip")
    try {
      context.contentResolver.openInputStream(uri)?.use { input ->
        FileOutputStream(tmpFile).use { output ->
          input.copyTo(output)
        }
      } ?: return false
    } catch (e: IOException) {
      Log.e(TAG, "Failed to copy driver URI", e)
      tmpFile.delete()
      return false
    }

    val metadata = readMetadata(tmpFile)
    if (metadata == null) {
      Log.e(TAG, "Invalid driver ZIP: missing or invalid meta.json")
      tmpFile.delete()
      return false
    }

    if (metadata.minApi > Build.VERSION.SDK_INT) {
      Log.e(TAG, "Driver requires API ${metadata.minApi}, device is ${Build.VERSION.SDK_INT}")
      tmpFile.delete()
      return false
    }

    val safeName = metadata.name
      ?.trim()
      ?.replace(Regex("[^A-Za-z0-9._-]+"), "_")
      ?.trim('.', '_')
      ?.takeIf { it.isNotEmpty() }
      ?: "custom_driver"
    val namedFile = File(driverStorageDir, "$safeName.zip")
    if (!tmpFile.renameTo(namedFile)) {
      try {
        tmpFile.copyTo(namedFile, overwrite = true)
        tmpFile.delete()
      } catch (e: IOException) {
        Log.e(TAG, "Failed to save driver ZIP", e)
        tmpFile.delete()
        return false
      }
    }

    return installDriver(namedFile)
  }

  fun installDriver(driverZip: File): Boolean {
    val metadata = readMetadata(driverZip)
    if (metadata == null) {
      Log.e(TAG, "Cannot install driver: missing or invalid meta.json in ${driverZip.name}")
      return false
    }
    if (metadata.minApi > Build.VERSION.SDK_INT) {
      Log.e(TAG, "Driver ${driverZip.name} requires API ${metadata.minApi}, device is ${Build.VERSION.SDK_INT}")
      return false
    }
    val installDir = File(driverInstallDir)
    installDir.deleteRecursively()
    if (!installDir.mkdirs() && !installDir.isDirectory) {
      Log.e(TAG, "Failed to create driver install directory")
      return false
    }
    val installRoot = installDir.canonicalFile
    val installRootPrefix = installRoot.path + File.separator

    try {
      ZipFile(driverZip).use { zip ->
        zip.entries().asSequence().forEach { entry ->
          val outFile = File(installRoot, entry.name).canonicalFile
          if (outFile != installRoot && !outFile.path.startsWith(installRootPrefix)) {
            throw IOException("Driver ZIP entry escapes install directory: ${entry.name}")
          }
          if (entry.isDirectory) {
            if (!outFile.mkdirs() && !outFile.isDirectory) {
              throw IOException("Failed to create driver directory: ${entry.name}")
            }
          } else {
            val parent = outFile.parentFile
            if (parent != null && !parent.mkdirs() && !parent.isDirectory) {
              throw IOException("Failed to create driver directory: ${entry.name}")
            }
            zip.getInputStream(entry).use { input ->
              FileOutputStream(outFile).use { output ->
                input.copyTo(output)
              }
            }
          }
        }
      }
    } catch (e: Exception) {
      Log.e(TAG, "Failed to extract driver", e)
      return false
    }

    val library = findInstalledLibrary()
    if (library == null || !isArm64Elf(File(installDir, library))) {
      Log.e(TAG, "Driver ZIP failed validation: no usable arm64-v8a Vulkan .so")
      installDir.deleteRecursively()
      return false
    }
    Log.i(TAG, "Installed GPU driver library: $library")
    return true
  }

  fun installDefaultDriver() {
    File(driverInstallDir).deleteRecursively()
    File(driverInstallDir).mkdirs()
  }

  fun getInstalledDriverName(): String? {
    val metaFile = File(driverInstallDir, META_JSON)
    if (!metaFile.exists()) return null
    return try {
      val json = JSONObject(metaFile.readText())
      json.optionalString("name")
    } catch (e: Exception) {
      null
    }
  }

  fun getInstalledDriverLibrary(): String? {
    val name = findInstalledLibrary() ?: return null
    if (!isArm64Elf(File(driverInstallDir, name))) {
      Log.e(TAG, "Installed driver $name is not an arm64-v8a ELF")
      return null
    }
    return name
  }

  fun getAvailableDrivers(): List<DriverMetadata> {
    val dir = File(driverStorageDir)
    if (!dir.exists()) return emptyList()
    return dir.listFiles()
      ?.filter { it.extension == "zip" }
      ?.mapNotNull { readMetadata(it)?.copy(path = it.absolutePath) }
      ?.sortedBy { it.name }
      ?: emptyList()
  }

  fun readMetadata(zipFile: File): DriverMetadata? {
    if (!zipFile.exists()) return null
    try {
      ZipFile(zipFile).use { zip ->
        val entries = zip.entries()
        while (entries.hasMoreElements()) {
          val entry = entries.nextElement()
          if (!entry.isDirectory && entry.name.equals(META_JSON, ignoreCase = true)) {
            zip.getInputStream(entry).use { input ->
              val text = input.bufferedReader().readText()
              val json = JSONObject(text)
              return DriverMetadata(
                name = json.optionalString("name"),
                description = json.optionalString("description"),
                author = json.optionalString("author"),
                libraryName = json.optionalString("libraryName"),
                minApi = json.optInt("minApi", 0),
                path = zipFile.absolutePath
              )
            }
          }
        }
      }
    } catch (e: Exception) {
      Log.e(TAG, "Failed to read driver metadata from ${zipFile.name}", e)
    }
    return null
  }

  private fun JSONObject.optionalString(key: String): String? {
    return optString(key)
      .trim()
      .takeIf { it.isNotEmpty() && !it.equals("null", ignoreCase = true) }
  }

  private external fun nativeInitializeDriver(
    hookLibDir: String?,
    customDriverDir: String?,
    customDriverName: String?
  ): Boolean

  data class DriverMetadata(
    val name: String? = null,
    val description: String? = null,
    val author: String? = null,
    val libraryName: String? = null,
    val minApi: Int = 0,
    val path: String? = null
  )
}
