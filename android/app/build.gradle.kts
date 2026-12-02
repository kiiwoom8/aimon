plugins { id("com.android.application") }

val buildNumber = (System.getenv("GITHUB_RUN_NUMBER") ?: "1").toInt()
val motionAssets = tasks.register<Sync>("stageMotionPack") {
    // Nyamo (docs/SPECIES.md 8): the pack (zlib blocks) and its clip table, written by tools/aimon_pack_species.py
    from(rootProject.file("../assets/species/nyamo/pack")) { include("nyamo-z.vtm", "nyamo.clips") }
    // the teleport effect strip every form shares (docs/ANIMATION.md 6, tools/aimon_fx_sheet.py)
    from(rootProject.file("../assets/effects/teleport")) { include("teleport.png") }
    // the evolution effect strip (docs/ANIMATION.md 7)
    from(rootProject.file("../assets/effects/evolve")) { include("evolve.png") }
    into(layout.buildDirectory.dir("generated/motionAssets"))
}

android {
    namespace = "com.kiiwoom8.aimon"
    compileSdk = 34
    defaultConfig {
        applicationId = "com.kiiwoom8.aimon"
        minSdk = 29
        targetSdk = 34
        versionCode = buildNumber
        versionName = "1.$buildNumber"
        ndk { abiFilters += listOf("arm64-v8a", "armeabi-v7a", "x86_64") }
        testInstrumentationRunner = "androidx.test.runner.AndroidJUnitRunner"
    }
    externalNativeBuild { cmake { path = file("src/main/cpp/CMakeLists.txt") } }
    sourceSets["main"].assets.srcDir(layout.buildDirectory.dir("generated/motionAssets"))
    androidResources { noCompress += listOf("bin", "vtm") }
    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
}
tasks.named("preBuild") { dependsOn(motionAssets) }

dependencies {
    implementation("androidx.core:core:1.13.1")
    androidTestImplementation("androidx.test.ext:junit:1.2.1")
    androidTestImplementation("androidx.test:runner:1.6.2")
    androidTestImplementation("androidx.test.uiautomator:uiautomator:2.3.0")
}
