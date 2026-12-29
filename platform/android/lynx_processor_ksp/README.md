# Lynx Processor for KSP

`lynx-processor-ksp` runs the Lynx annotation processors on
[KSP](https://github.com/google/ksp). It generates the same Java sources as
`lynx-processor` does under javac or kapt (behaviors, props setters, UI method
invokers, JSI property descriptors and library providers), so Kotlin projects
no longer need kapt for Lynx.

```kotlin
plugins {
    id("com.google.devtools.ksp")
}

dependencies {
    // was: kapt("org.lynxsdk.lynx:lynx-processor:<version>")
    ksp("org.lynxsdk.lynx:lynx-processor-ksp:<version>")
}
```

Projects that use the Lynx library plugin (`org.lynxsdk.lynx.library-build`) get
`lynx.library.packageName` passed to KSP automatically. Otherwise pass it the
same way as the kapt option:

```kotlin
ksp {
    arg("lynx.library.packageName", "com.example.generated")
}
```

`lynx-processor` stays available for javac and kapt users.
