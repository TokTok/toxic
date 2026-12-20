// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright © 2026 The TokTok team.

package chat.tox.toxic

import android.util.Base64
import android.util.Log
import java.io.File
import java.io.IOException
import java.io.Writer
import java.security.GeneralSecurityException
import java.security.KeyStore
import java.security.cert.Certificate
import java.security.cert.X509Certificate

/**
 * Export trusted Android certificates for OpenSSL. Android hashes certificate filenames with an
 * algorithm that OpenSSL no longer uses, so we combine them into a single PEM file instead.
 */
object Certificates {
    private const val TAG = "toxic"

    private fun subject(certificate: Certificate) =
        (certificate as? X509Certificate)?.subjectX500Principal?.name ?: certificate.type

    /**
     * Write all trusted system and user certificates readable by OpenSSL to dir/cacerts.pem.
     */
    fun export(dir: File) {
        val file = File(dir, "cacerts.pem")
        val temp = File(dir, "cacerts.pem.new")

        try {
            val store = KeyStore.getInstance("AndroidCAStore").apply { load(null) }
            val written = temp.writer(Charsets.US_ASCII).use { writeAll(store, it) }
            Log.i(TAG, "trusting $written certificates")

            if (!temp.renameTo(file)) {
                Log.w(TAG, "can't replace $file")
                temp.delete()
            }
        } catch (e: GeneralSecurityException) {
            exportFailed(temp, e)
        } catch (e: IOException) {
            exportFailed(temp, e)
        }
    }

    private fun writeAll(store: KeyStore, out: Writer): Int {
        var written = 0

        for (alias in store.aliases()) {
            val certificate = store.getCertificate(alias) ?: continue
            val der = certificate.encoded

            // OpenSSL rejects the entire bundle if any certificate fails to parse.
            if (!Terminal.readsCertificate(der)) {
                Log.w(TAG, "OpenSSL can't read certificate $alias: ${subject(certificate)}")
                continue
            }

            out.write("-----BEGIN CERTIFICATE-----\n")
            out.write(Base64.encodeToString(der, Base64.DEFAULT))
            out.write("-----END CERTIFICATE-----\n")
            ++written
        }

        return written
    }

    private fun exportFailed(temp: File, e: Exception) {
        temp.delete()
        // toxic can still start, but HTTPS node list downloads will fail.
        Log.w(TAG, "can't export the trusted certificates", e)
    }
}
