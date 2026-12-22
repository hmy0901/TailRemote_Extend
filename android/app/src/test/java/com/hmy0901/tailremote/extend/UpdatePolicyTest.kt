package com.hmy0901.tailremote.extend

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File
import java.security.KeyPairGenerator
import java.security.Signature
import java.security.spec.ECGenParameterSpec
import java.util.Base64

class UpdatePolicyTest {

    @Test
    fun semVerOrderingAndNoDowngrade() {
        assertTrue(UpdatePolicy.isNewerSemVer("0.1.0-beta.2", "0.1.0-beta.1"))
        assertTrue(UpdatePolicy.isNewerSemVer("0.1.0-beta.10", "0.1.0-beta.2"))
        assertFalse(UpdatePolicy.isNewerSemVer("0.1.0-beta.2", "0.1.0-beta.10"))
        assertTrue(UpdatePolicy.isNewerSemVer("0.1.0-rc.1", "0.1.0-beta.10"))
        assertTrue(UpdatePolicy.isNewerSemVer("0.1.0", "0.1.0-rc.1"))
        assertFalse(UpdatePolicy.isNewerSemVer("0.1.0-rc.1", "0.1.0"))
        assertFalse(UpdatePolicy.isNewerSemVer("0.1.0", "0.1.0"))
        assertFalse(UpdatePolicy.isNewerSemVer("0.0.9", "0.1.0"))
    }

    @Test
    fun stableAndBetaChannelSelection() {
        val releases = listOf(
            UpdatePolicy.ReleaseCandidate("v0.1.0-beta.1", "0.1.0-beta.1", "", "", "", "", draft = false, prerelease = true),
            UpdatePolicy.ReleaseCandidate("v0.1.0-beta.10", "0.1.0-beta.10", "", "", "", "", draft = false, prerelease = true),
            UpdatePolicy.ReleaseCandidate("v0.1.0", "0.1.0", "", "", "", "", draft = false, prerelease = false),
            UpdatePolicy.ReleaseCandidate("v0.2.0-beta.1", "0.2.0-beta.1", "", "", "", "", draft = false, prerelease = true),
            UpdatePolicy.ReleaseCandidate("v0.3.0", "0.3.0", "", "", "", "", draft = true, prerelease = false)
        )

        val stable = UpdatePolicy.selectBestRelease(releases, "0.1.0-beta.1", UpdatePolicy.Channel.STABLE)
        assertNotNull(stable)
        assertEquals("0.1.0", stable!!.version)

        assertNull(UpdatePolicy.selectBestRelease(releases, "0.1.0", UpdatePolicy.Channel.STABLE))

        val beta = UpdatePolicy.selectBestRelease(releases, "0.1.0-beta.1", UpdatePolicy.Channel.BETA)
        assertNotNull(beta)
        assertEquals("0.2.0-beta.1", beta!!.version)

        // Switching from 0.2.0-beta.1 to stable must NOT downgrade to 0.1.0
        assertNull(UpdatePolicy.selectBestRelease(releases, "0.2.0-beta.1", UpdatePolicy.Channel.STABLE))
    }

    @Test
    fun urlAllowlistRejectsUpstreamAndHttp() {
        assertTrue(UpdatePolicy.isApprovedReleaseUrl("https://github.com/hmy0901/TailRemote_Extend/releases/download/v0.1.0-beta.1/update-manifest.json"))
        assertTrue(UpdatePolicy.isApprovedReleaseUrl("https://objects.githubusercontent.com/asset/foo.apk"))
        assertFalse(UpdatePolicy.isApprovedReleaseUrl("http://github.com/hmy0901/TailRemote_Extend/releases/download/v0.1.0/a.apk"))
        assertFalse(UpdatePolicy.isApprovedReleaseUrl("https://updates.tailremote.com/latest.json"))
        assertFalse(UpdatePolicy.isApprovedReleaseUrl("https://github.com/LewisOrton/tailremote/releases/download/v2.4.0/a.apk"))
    }

    @Test
    fun ecdsaP256SignatureVerificationAndSha256() {
        // Ensure embedded pinned public key loads cleanly
        val pinnedPub = UpdatePolicy.loadPinnedPublicKey()
        assertEquals("EC", pinnedPub.algorithm)

        val kpg = KeyPairGenerator.getInstance("EC")
        kpg.initialize(ECGenParameterSpec("secp256r1"))
        val kp = kpg.generateKeyPair()

        val payload = "{\"version\":\"0.1.0-beta.1\"}".toByteArray(Charsets.UTF_8)
        val signer = Signature.getInstance("SHA256withECDSA")
        signer.initSign(kp.private)
        signer.update(payload)
        val sigB64 = Base64.getEncoder().encodeToString(signer.sign())

        assertTrue(UpdatePolicy.verifyManifestSignature(payload, sigB64, kp.public))
        assertFalse(UpdatePolicy.verifyManifestSignature("tampered".toByteArray(Charsets.UTF_8), sigB64, kp.public))
        assertFalse(UpdatePolicy.verifyManifestSignature(payload, sigB64, pinnedPub)) // Wrong key rejected!
        assertFalse(UpdatePolicy.verifyManifestSignature(payload, "corrupted!!!", kp.public))

        val tmp = File.createTempFile("tr-sha-", ".bin")
        try {
            tmp.writeText("tailremote-extend-sha256-test")
            val sha = UpdatePolicy.computeSha256Hex(tmp)
            assertTrue(UpdatePolicy.isValidSha256Hex(sha))
        } finally {
            tmp.delete()
        }
    }

    @Test
    fun beta1ToBeta2UpgradeCompatibility() {
        val releases = listOf(
            UpdatePolicy.ReleaseCandidate("v0.1.0-beta.1", "0.1.0-beta.1", "", "", "", "", draft = false, prerelease = true),
            UpdatePolicy.ReleaseCandidate("v0.1.0-beta.2", "0.1.0-beta.2", "", "", "", "", draft = false, prerelease = true)
        )
        assertEquals("0.1.0-beta.2", UpdatePolicy.selectBestRelease(releases, "0.1.0-beta.1", UpdatePolicy.Channel.BETA)?.version)
        assertNull(UpdatePolicy.selectBestRelease(releases, "0.1.0-beta.1", UpdatePolicy.Channel.STABLE))
        assertNull(UpdatePolicy.selectBestRelease(releases, "0.1.0-beta.2", UpdatePolicy.Channel.BETA))
    }

    @Test
    fun beta2ToAlpha020UpgradePolicy() {
        val releases = listOf(
            UpdatePolicy.ReleaseCandidate("v0.1.0-beta.2", "0.1.0-beta.2", "", "", "", "", draft = false, prerelease = true),
            UpdatePolicy.ReleaseCandidate("v0.2.0-alpha.1", "0.2.0-alpha.1", "", "", "", "", draft = false, prerelease = true)
        )
        assertEquals("0.2.0-alpha.1", UpdatePolicy.selectBestRelease(releases, "0.1.0-beta.2", UpdatePolicy.Channel.BETA)?.version)
        assertNull(UpdatePolicy.selectBestRelease(releases, "0.1.0-beta.2", UpdatePolicy.Channel.STABLE))
    }
}
