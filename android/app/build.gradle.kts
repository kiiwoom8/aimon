plugins { id("com.android.application") }

val buildNumber = (System.getenv("GITHUB_RUN_NUMBER") ?: "1").toInt()
val motionAssets = tasks.register<Sync>("stageMotionPack") {
    from(rootProject.file("../assets/tailmon/motion-z.bin"))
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
    androidResources { noCompress += "bin" }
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
