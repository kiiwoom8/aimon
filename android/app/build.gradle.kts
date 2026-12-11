plugins { id("com.android.application") }

val buildNumber = (System.getenv("GITHUB_RUN_NUMBER") ?: "1").toInt()
// CI's emulator job builds only the ABI it runs on (-Paimon.abi=x86_64, android.yml); every other build has all three
val onlyAbi: String? = providers.gradleProperty("aimon.abi").orNull
val motionAssets = tasks.register<Sync>("stageMotionPack") {
    // the teleport effect strip every form shares (docs/ANIMATION.md 6, tools/aimon_fx_sheet.py)
    from(rootProject.file("../assets/effects/teleport")) { include("teleport.png") }
    // the evolution effect strip (docs/ANIMATION.md 7)
    from(rootProject.file("../assets/effects/evolve")) { include("evolve.png") }
    into(layout.buildDirectory.dir("generated/motionAssets"))
}
// Nyamo's pack (docs/SPECIES.md 8): the zlib blocks and the clip table, written by tools/aimon_pack_species.py. Only the
// DEBUG build carries it (src/debug assets below): the release APK and the Play bundle download it on first run like every
// other form (AimonPacks.java), which took the APK from 21 MB to about 5 MB; the instrumentation tests run the debug build
// and need her pack at once, with no network.
val nyamoPack = tasks.register<Sync>("stageNyamoPack") {
    from(rootProject.file("../assets/species/nyamo/pack")) { include("nyamo-z.vtm", "nyamo.clips") }
    into(layout.buildDirectory.dir("generated/nyamoPack"))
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
        ndk { abiFilters += if (onlyAbi != null) listOf(onlyAbi) else listOf("arm64-v8a", "armeabi-v7a", "x86_64") }
        testInstrumentationRunner = "androidx.test.runner.AndroidJUnitRunner"
    }
    buildFeatures { buildConfig = true }
    buildTypes {
        // BuildConfig.SELF_UPDATE: the APK on GitHub updates itself (Updater.java); the Google Play build never does
        // (Play policy: no installing apps, no code from outside Play; docs/LAUNCH.md 3).
        // BuildConfig.PAGE_ACCESS: the opt-in accessibility service behind 이 페이지 추가 (PageAddressService); the Play build has none
        getByName("release") { buildConfigField("boolean", "SELF_UPDATE", "true"); buildConfigField("boolean", "PAGE_ACCESS", "true") }
        getByName("debug") { buildConfigField("boolean", "SELF_UPDATE", "true"); buildConfigField("boolean", "PAGE_ACCESS", "true") }
        // `gradle bundlePlay` -> app/build/outputs/bundle/play/app-play.aab; src/play/AndroidManifest.xml drops the
        // install permissions. Signed with the upload key by CI (android.yml), never by Gradle.
        create("play") {
            initWith(getByName("release"))
            matchingFallbacks += listOf("release")
            buildConfigField("boolean", "SELF_UPDATE", "false")
            buildConfigField("boolean", "PAGE_ACCESS", "false")
        }
    }
    externalNativeBuild { cmake { path = file("src/main/cpp/CMakeLists.txt") } }
    sourceSets["main"].assets.srcDir(layout.buildDirectory.dir("generated/motionAssets"))
    sourceSets["debug"].assets.srcDir(layout.buildDirectory.dir("generated/nyamoPack"))
    androidResources { noCompress += listOf("bin", "vtm") }
    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
}
tasks.named("preBuild") { dependsOn(motionAssets) }
tasks.matching { it.name == "preDebugBuild" }.configureEach { dependsOn(nyamoPack) }

dependencies {
    implementation("androidx.core:core:1.13.1")
    androidTestImplementation("androidx.test.ext:junit:1.2.1")
    androidTestImplementation("androidx.test:runner:1.6.2")
    androidTestImplementation("androidx.test.uiautomator:uiautomator:2.3.0")
}
