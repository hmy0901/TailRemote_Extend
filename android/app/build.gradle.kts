plugins {
    id("com.android.application")
    id("org.jetbrains.kotlin.android")
}

val appVersionName = (project.findProperty("versionName") as String?)?.takeIf { it.isNotBlank() } ?: "0.2.0-alpha.1"
val appVersionCode = (project.findProperty("versionCode") as String?)?.toIntOrNull() ?: 20001

val keystorePath = System.getenv("ANDROID_KEYSTORE_PATH")?.takeIf { it.isNotBlank() }
val keystorePassword = System.getenv("ANDROID_KEYSTORE_PASSWORD")?.takeIf { it.isNotBlank() }
val keyAliasEnv = System.getenv("ANDROID_KEY_ALIAS")?.takeIf { it.isNotBlank() }
val keyPasswordEnv = System.getenv("ANDROID_KEY_PASSWORD")?.takeIf { it.isNotBlank() }
val hasReleaseSigning = keystorePath != null &&
    file(keystorePath).exists() &&
    keystorePassword != null &&
    keyAliasEnv != null &&
    keyPasswordEnv != null

android {
    namespace = "com.hmy0901.tailremote.extend"
    compileSdk = 36

    defaultConfig {
        applicationId = "com.hmy0901.tailremote.extend"
        minSdk = 26
        targetSdk = 35
        versionCode = appVersionCode
        versionName = appVersionName
        testInstrumentationRunner = "androidx.test.runner.AndroidJUnitRunner"

        buildConfigField("String", "UPDATE_REPO", "\"hmy0901/TailRemote_Extend\"")
        buildConfigField("String", "SOURCE_URL", "\"https://github.com/hmy0901/TailRemote_Extend/tree/v${appVersionName}\"")
        buildConfigField("String", "RELEASES_URL", "\"https://github.com/hmy0901/TailRemote_Extend/releases\"")
        buildConfigField("boolean", "HAS_RELEASE_SIGNING", hasReleaseSigning.toString())
    }

    signingConfigs {
        if (hasReleaseSigning) {
            create("release") {
                storeFile = file(keystorePath!!)
                storePassword = keystorePassword
                keyAlias = keyAliasEnv
                keyPassword = keyPasswordEnv
                enableV1Signing = true
                enableV2Signing = true
                enableV3Signing = true
            }
        }
    }

    buildTypes {
        release {
            isMinifyEnabled = true
            isShrinkResources = true
            proguardFiles(
                getDefaultProguardFile("proguard-android-optimize.txt"),
                "proguard-rules.pro"
            )
            if (hasReleaseSigning) {
                signingConfig = signingConfigs.getByName("release")
            }
        }
        debug {
            isMinifyEnabled = false
        }
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }

    kotlinOptions {
        jvmTarget = "17"
    }

    buildFeatures {
        buildConfig = true
    }

    lint {
        abortOnError = true
        warningsAsErrors = false
        checkReleaseBuilds = false
    }
}

dependencies {
    implementation("androidx.core:core-ktx:1.15.0")
    implementation("androidx.appcompat:appcompat:1.7.0")
    implementation("androidx.constraintlayout:constraintlayout:2.2.0")
    implementation("io.github.webrtc-sdk:android:150.7871.10")

    testImplementation("junit:junit:4.13.2")
    testImplementation("org.json:json:20240303")
}

// Fail build if any WebView / androidx.webkit dependency sneaks back into main sources.
tasks.register("verifyNoWebView") {
    group = "verification"
    description = "Ensures Android app contains zero WebView or androidx.webkit references."
    doLast {
        val mainDir = file("src/main")
        val forbidden = listOf(
            Regex("""android\.webkit\.WebView"""),
            Regex("""androidx\.webkit"""),
            Regex("""<WebView\b"""),
            Regex("""JavascriptInterface""")
        )
        val hits = mutableListOf<String>()
        mainDir.walkTopDown().filter { it.isFile }.forEach { f ->
            if (f.extension in setOf("kt", "java", "xml")) {
                val text = f.readText()
                forbidden.forEach { rx ->
                    if (rx.containsMatchIn(text)) {
                        hits.add("${f.relativeTo(projectDir)} matched ${rx.pattern}")
                    }
                }
            }
        }
        if (hits.isNotEmpty()) {
            throw GradleException("WebView reference detected in native Android app:\n" + hits.joinToString("\n"))
        }
        println("verifyNoWebView: CLEAN (zero WebView/JavascriptInterface references in src/main)")
    }
}
