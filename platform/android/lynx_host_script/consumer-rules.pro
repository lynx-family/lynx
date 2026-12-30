# Keep the optional runtime's JNI entry points during shrinking.
-keep class com.lynx.hsr.LynxHostScriptRuntime { *; }
-keep interface com.lynx.hsr.LynxHostScriptRuntime$TransportDelegate { *; }
-keep class com.lynx.hsr.HostScriptResourceHooks { *; }
-keep class com.lynx.hsr.HostScriptViewHooks { *; }
-keep class com.lynx.hsr.HostScriptPlatformHooks { *; }
-keep interface com.lynx.hsr.HostScriptPlatformHooks$Callback { *; }
-keep interface com.lynx.hsr.HostScriptPlatformHooks$Delegate { *; }
-keepclassmembers class com.lynx.devtool.LynxInspectorOwner { public int getSessionID(); }
