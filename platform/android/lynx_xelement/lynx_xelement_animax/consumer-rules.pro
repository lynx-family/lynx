-keepclassmembers class *  {
    @com.lynx.tasm.behavior.LynxProp <methods>;
    @com.lynx.tasm.behavior.LynxPropGroup <methods>;
    @com.lynx.tasm.behavior.LynxUIMethod <methods>;
}

-keep @androidx.annotation.Keep class *
-keepclassmembers class * {
    @androidx.annotation.Keep *;
}

# Older Lynx versions do not have these classes. The AnimaX loader uses them
# only while resource load reporting is enabled.
-dontwarn com.lynx.tasm.resourceprovider.LynxResourceResponseInfo
-dontwarn com.lynx.tasm.resourceprovider.LynxResourceResponseInfo$Source
