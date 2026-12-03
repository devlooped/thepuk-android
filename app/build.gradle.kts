plugins {
    id("com.android.application")
    id("org.jetbrains.kotlin.plugin.compose")
}

// A sample app: the puk full screen, for tablets and photo frames (launcher) and Android TV (Leanback).
android {
    namespace = "bot.puk.android.sample"
    compileSdk = 37

    defaultConfig {
        applicationId = "bot.puk.android.sample"
        minSdk = 29  // Android 10
        targetSdk = 37
        versionCode = 1
        versionName = "0.1"
    }
    buildTypes {
        release {
            isMinifyEnabled = true
            isShrinkResources = true
            proguardFiles(getDefaultProguardFile("proguard-android-optimize.txt"))
        }
    }
    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
    buildFeatures {
        compose = true
    }
}

dependencies {
    implementation(project(":library"))
    implementation("androidx.core:core-ktx:1.19.1")
    implementation("androidx.activity:activity-compose:1.13.0")
    implementation(platform("androidx.compose:compose-bom:2026.09.00"))
    implementation("androidx.compose.ui:ui")
    implementation("androidx.compose.foundation:foundation")
}
