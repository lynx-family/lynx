// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
package com.lynx.explorer;

import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.ActivityInfo;
import android.content.res.AssetManager;
import android.content.res.Configuration;
import android.graphics.Color;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.util.DisplayMetrics;
import android.util.Log;
import android.view.Display;
import android.view.DisplayCutout;
import android.view.Menu;
import android.view.MenuItem;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowManager;
import android.widget.FrameLayout;
import android.widget.TextView;
import androidx.appcompat.app.AppCompatActivity;
import androidx.appcompat.widget.Toolbar;
import androidx.core.view.WindowCompat;
import androidx.core.view.WindowInsetsControllerCompat;
import com.lynx.explorer.input.LynxExplorerInput;
import com.lynx.explorer.loading.ExplorerLoadingView;
import com.lynx.explorer.modules.LynxSettingManager;
import com.lynx.explorer.provider.DemoGenericResourceFetcher;
import com.lynx.explorer.provider.DemoMediaResourceFetcher;
import com.lynx.explorer.provider.DemoTemplateResourceFetcher;
import com.lynx.explorer.routing.RequestedRuntime;
import com.lynx.explorer.routing.RouteCoordinator;
import com.lynx.explorer.routing.RouteResult;
import com.lynx.explorer.routing.RouteSource;
import com.lynx.explorer.sparkling.ExplorerAppearance;
import com.lynx.explorer.sparkling.ExplorerRuntimePreferences;
import com.lynx.explorer.transfer.TransferPlaygroundView;
import com.lynx.explorer.utils.QueryMapUtils;
import com.lynx.tasm.LynxBackgroundRuntime;
import com.lynx.tasm.LynxBackgroundRuntimeOptions;
import com.lynx.tasm.LynxBooleanOption;
import com.lynx.tasm.LynxEnv;
import com.lynx.tasm.LynxGroup;
import com.lynx.tasm.LynxView;
import com.lynx.tasm.LynxViewBuilder;
import com.lynx.tasm.LynxViewClient;
import com.lynx.tasm.TemplateBundle;
import com.lynx.tasm.TemplateData;
import com.lynx.tasm.ThreadStrategyForRendering;
import com.lynx.tasm.TimingHandler;
import com.lynx.tasm.behavior.Behavior;
import com.lynx.tasm.behavior.LynxContext;
import com.lynx.tasm.provider.AbsTemplateProvider;
import com.lynx.tasm.resourceprovider.LynxResourceCallback;
import com.lynx.tasm.resourceprovider.LynxResourceRequest;
import com.lynx.tasm.resourceprovider.LynxResourceResponse;
import com.lynx.tasm.resourceprovider.template.TemplateProviderResult;
import com.lynx.tasm.utils.DisplayMetricsHolder;
import com.lynx.xelement.XElementBehaviors;
import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.util.HashMap;
import java.util.Locale;
import java.util.Map;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;

public class LynxViewShellActivity extends AppCompatActivity {
  public static final String URL_KEY = "url";
  public static final String PREFERENCES = "ExplorerStorage";
  private static final String URL_PREFIX = "file://lynx?local://";
  private static final String TAG = "LynxViewShellActivity";
  private static final String HOME_PAGE_URL =
      "file://lynx?local://homepage.lynx.bundle?fullscreen=true";
  private static final Map<String, LynxGroup> sNamedGroups = new HashMap<>();
  private static final Map<String, LynxBackgroundRuntime> sGroupRuntimes = new HashMap<>();
  private static final int STANDALONE_FETCH_TIMEOUT_MS = 5000;
  private static final String DEFAULT_TOP_BAR_COLOR = "#F0F2F5";
  private static final String DEFAULT_TOP_BAR_TITLE_COLOR = "#000000";
  private static final String DEFAULT_TOP_BAR_BACK_BUTTON_STYLE = "light";
  private ViewGroup mLynxContainer;
  private LynxView mLynxView;
  private String mFrontendTheme;
  private boolean mDarkPlayground;
  private boolean mIsHomepage;
  private String mGroupName;
  private ExplorerLoadingView mLoadingView;
  private TimingHandler.ExtraTimingInfo extraTimingInfo = new TimingHandler.ExtraTimingInfo();

  @Override
  protected void onCreate(Bundle savedInstanceState) {
    super.onCreate(savedInstanceState);
    extraTimingInfo.mOpenTime = System.currentTimeMillis();
    extraTimingInfo.mContainerInitStart = System.currentTimeMillis();

    Intent intent = getIntent();

    // Check for initial URL from intent extra / data, used by automation.
    String initialUrl = intent.getStringExtra("lynx_initial_url");
    if (initialUrl != null && !initialUrl.isEmpty()
        && !intent.getBooleanExtra("explorer_coordinated", false)) {
      RouteResult result =
          RouteCoordinator.open(this, initialUrl, RequestedRuntime.AUTOMATIC, RouteSource.STARTUP);
      if (!result.getAccepted()) {
        Log.e(TAG, result.getCode() + ": " + result.getMessage());
      }
      finish();
      return;
    }
    if (initialUrl == null || initialUrl.isEmpty()) {
      initialUrl = intent.getStringExtra(URL_KEY);
    }
    if ((initialUrl == null || initialUrl.isEmpty()) && intent.getData() != null) {
      initialUrl = intent.getData().getQueryParameter(URL_KEY);
    }

    final String url = (initialUrl != null && !initialUrl.isEmpty()) ? initialUrl : HOME_PAGE_URL;
    if (initialUrl != null && !initialUrl.isEmpty()) {
      Log.d(TAG, "Opening initial URL: " + initialUrl);
    }

    setTopBarAppearance(url);
    mLynxContainer = findViewById(R.id.lynx_container);

    extraTimingInfo.mContainerInitEnd = System.currentTimeMillis();

    openTargetUrl(url);
  }

  @Override
  protected void onDestroy() {
    if (mLynxView != null) {
      mLynxView.destroy();
    }
    super.onDestroy();
  }

  @Override
  public boolean onCreateOptionsMenu(Menu menu) {
    if (mGroupName == null || mGroupName.isEmpty()) {
      return super.onCreateOptionsMenu(menu);
    }
    getMenuInflater().inflate(R.menu.card_menu, menu);
    return true;
  }

  @Override
  public boolean onOptionsItemSelected(MenuItem item) {
    if (item.getItemId() == android.R.id.home) {
      finish();
      return true;
    }
    if (item.getItemId() == R.id.action_open_another_page) {
      RouteResult result = RouteCoordinator.open(
          this, HOME_PAGE_URL, RequestedRuntime.LYNX, RouteSource.NATIVE_MODULE);
      if (!result.getAccepted()) {
        Log.e(TAG, result.getCode() + ": " + result.getMessage());
      }
      return true;
    }
    return super.onOptionsItemSelected(item);
  }

  public static boolean joinsGroup(String url) {
    QueryMapUtils queryMap = new QueryMapUtils();
    queryMap.parse(isAssetFilename(url) ? getAssetFilename(url) : url);
    String groupName = queryMap.getString("group");
    return groupName != null && !groupName.isEmpty();
  }

  private static synchronized LynxGroup namedGroup(String name) {
    LynxGroup group = sNamedGroups.get(name);
    if (group == null) {
      group = new LynxGroup.LynxGroupBuilder().setGroupName(name).build();
      sNamedGroups.put(name, group);
    }
    return group;
  }

  private static synchronized void startGroupRuntime(
      Context context, String name, LynxGroup group, String url, String entryName) {
    if (sGroupRuntimes.containsKey(name)) {
      return;
    }
    LynxBackgroundRuntime runtime =
        createStandaloneRuntime(context.getApplicationContext(), group, url, entryName);
    if (runtime != null) {
      sGroupRuntimes.put(name, runtime);
      Log.i(TAG, "Started standalone runtime for group " + name);
    }
  }

  private static LynxBackgroundRuntime createStandaloneRuntime(
      Context context, LynxGroup group, String url, String entryName) {
    byte[] data = fetchStandalone(context, url);
    if (data == null) {
      Log.e(TAG, "Failed to load standalone script " + url);
      return null;
    }
    LynxBackgroundRuntimeOptions options = new LynxBackgroundRuntimeOptions();
    if (group != null) {
      options.setLynxGroup(group);
    }
    options.setGenericResourceFetcher(new DemoGenericResourceFetcher());
    options.setMediaResourceFetcher(new DemoMediaResourceFetcher());
    options.setTemplateResourceFetcher(new DemoTemplateResourceFetcher(context));
    LynxBackgroundRuntime runtime =
        new LynxBackgroundRuntime(context, options, LynxEnv.inst().isDevtoolEnabled());
    if (entryName != null && !entryName.isEmpty()) {
      runtime.evaluateTemplateBundle(url, TemplateBundle.fromTemplate(data), entryName);
    } else {
      runtime.evaluateJavaScript(url, new String(data, StandardCharsets.UTF_8));
    }
    return runtime;
  }

  private static byte[] fetchStandalone(Context context, String url) {
    final byte[][] result = new byte[1][];
    CountDownLatch latch = new CountDownLatch(1);
    new DemoTemplateResourceFetcher(context).fetchTemplate(
        new LynxResourceRequest(url, LynxResourceRequest.LynxResourceType.LynxResourceTypeTemplate),
        new LynxResourceCallback<TemplateProviderResult>() {
          @Override
          public void onResponse(LynxResourceResponse<TemplateProviderResult> response) {
            if (response.getData() != null) {
              result[0] = response.getData().getTemplateBinary();
            }
            latch.countDown();
          }
        });
    try {
      latch.await(STANDALONE_FETCH_TIMEOUT_MS, TimeUnit.MILLISECONDS);
    } catch (InterruptedException e) {
      Thread.currentThread().interrupt();
    }
    return result[0];
  }

  private String getStorageItem(String key) {
    SharedPreferences p = this.getSharedPreferences(PREFERENCES, Context.MODE_PRIVATE);
    String value = p.getString(key, null);
    return value;
  }

  private void setTopBarAppearance(String url) {
    if (isAssetFilename(url)) {
      url = getAssetFilename(url);
    }

    QueryMapUtils queryMap = new QueryMapUtils();
    queryMap.parse(url);
    mGroupName = queryMap.getString("group");
    boolean isFullscreen = queryMap.getBoolean("fullscreen", false);
    if (queryMap.getBoolean("transferPlayground", false)) {
      String preference = getStorageItem("preferredTheme");
      boolean systemDark =
          (getResources().getConfiguration().uiMode & Configuration.UI_MODE_NIGHT_MASK)
          == Configuration.UI_MODE_NIGHT_YES;
      mDarkPlayground = "Dark".equals(preference)
          || (!"Light".equals(preference)
              && ("dark".equals(queryMap.getString("back_button_style")) || systemDark));
    }

    if (!isFullscreen) {
      setContentView(R.layout.default_display);

      Toolbar toolbar = findViewById(R.id.toolbar);

      setWindowColor(toolbar, queryMap);
      setBackButtonStyle(toolbar, queryMap);
      setActionBarTitle(toolbar, queryMap);

      setSupportActionBar(toolbar);
      getSupportActionBar().setDisplayShowTitleEnabled(false);
      getSupportActionBar().setDisplayHomeAsUpEnabled(true);
    } else {
      setContentView(R.layout.fullscreen_display);
      setStatusBarAppearance();
    }
  }

  private void setWindowColor(Toolbar toolbar, QueryMapUtils queryMap) {
    String defaultColor = mDarkPlayground ? "#181D25" : DEFAULT_TOP_BAR_COLOR;
    int color = Color.parseColor(
        queryMap.contains("bar_color") ? "#" + queryMap.getString("bar_color") : defaultColor);
    toolbar.setBackgroundColor(color);
    getWindow().setStatusBarColor(color);
    getWindow().getDecorView().setBackgroundColor(color);
    if (queryMap.getBoolean("transferPlayground", false)) {
      WindowCompat.getInsetsController(getWindow(), getWindow().getDecorView())
          .setAppearanceLightStatusBars(Color.luminance(color) > 0.179);
    }
  }

  private void setBackButtonStyle(Toolbar toolbar, QueryMapUtils queryMap) {
    String backButtonStyle = queryMap.contains("back_button_style")
        ? queryMap.getString("back_button_style")
        : (mDarkPlayground ? "dark" : DEFAULT_TOP_BAR_BACK_BUTTON_STYLE);
    if (backButtonStyle.equals("dark")) {
      toolbar.setNavigationIcon(R.drawable.back_dark);

      mFrontendTheme = "dark";
    } else {
      toolbar.setNavigationIcon(R.drawable.back_light);

      mFrontendTheme = "light";
    }
  }

  private void setActionBarTitle(Toolbar toolbar, QueryMapUtils queryMap) {
    TextView tv = toolbar.findViewById(R.id.toolbar_title);
    String title = queryMap.contains("title") ? queryMap.getString("title") : null;
    String titleColor = queryMap.contains("title_color")
        ? "#" + queryMap.getString("title_color")
        : (mDarkPlayground ? "#FFFFFF" : DEFAULT_TOP_BAR_TITLE_COLOR);

    if (tv != null) {
      tv.setText(title);
      tv.setTextColor(Color.parseColor(titleColor));
    }
  }

  public boolean isNotchScreen() {
    if (Build.VERSION.SDK_INT < Build.VERSION_CODES.Q) {
      return false;
    }

    WindowManager windowManager = getSystemService(WindowManager.class);
    if (windowManager == null) {
      return false;
    }

    Display display = windowManager.getDefaultDisplay();
    DisplayCutout cutout = display.getCutout();
    return cutout != null;
  }

  private void setStatusBarAppearance() {
    if (Build.VERSION.SDK_INT < Build.VERSION_CODES.P) {
      return;
    }

    if (isNotchScreen()) {
      WindowManager.LayoutParams params = getWindow().getAttributes();
      params.layoutInDisplayCutoutMode =
          WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
      getWindow().setAttributes(params);
      getWindow().getDecorView().setSystemUiVisibility(
          View.SYSTEM_UI_FLAG_FULLSCREEN | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN);
    }

    WindowInsetsControllerCompat windowInsetsController =
        WindowCompat.getInsetsController(getWindow(), getWindow().getDecorView());

    windowInsetsController.setSystemBarsBehavior(
        WindowInsetsControllerCompat.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
  }

  private void openTargetUrl(String url) {
    if (url == null) {
      Log.i(TAG, "openTargetUrl failed: url is null.");
      return;
    }
    mIsHomepage = url.contains("homepage.lynx.bundle");

    LynxViewBuilder builder = new LynxViewBuilder();
    builder.addBehaviors(new ImageBehavior().create());
    builder.addBehaviors(new XElementBehaviors().create());
    // for homepage only
    builder.addBehavior(new Behavior("explorer-input", false) {
      @Override
      public LynxExplorerInput createUI(LynxContext context) {
        return new LynxExplorerInput(context);
      }
    });
    builder.setEnableGenericResourceFetcher(LynxBooleanOption.TRUE);
    builder.setGenericResourceFetcher(new DemoGenericResourceFetcher());
    builder.setTemplateResourceFetcher(new DemoTemplateResourceFetcher(this));
    builder.setMediaResourceFetcher(new DemoMediaResourceFetcher());
    builder.setThreadStrategyForRendering(
        LynxSettingManager.getInstance().getSettingInfo().strategy == 0
            ? ThreadStrategyForRendering.ALL_ON_UI
            : ThreadStrategyForRendering.MOST_ON_TASM);
    builder.setColorScheme(
        ExplorerAppearance.resolveColorScheme(this, ExplorerAppearance.read(this)));
    // Parse the URL parameters and specify the LynxView width, height, and density according to the
    // parameters.
    QueryMapUtils queryMap = new QueryMapUtils();
    if (isAssetFilename(url)) {
      queryMap.parse(getAssetFilename(url));
    } else {
      queryMap.parse(url);
    }

    String groupName = queryMap.getString("group");
    String standaloneUrl = queryMap.getString("standalone_url");
    String standaloneEntryName = queryMap.getString("standalone_entry_name");
    boolean hasStandaloneUrl = standaloneUrl != null && !standaloneUrl.isEmpty();
    if (groupName != null && !groupName.isEmpty()) {
      LynxGroup group = namedGroup(groupName);
      builder.setLynxGroup(group);
      if (hasStandaloneUrl) {
        startGroupRuntime(this, groupName, group, standaloneUrl, standaloneEntryName);
      }
    } else if (hasStandaloneUrl) {
      LynxBackgroundRuntime runtime =
          createStandaloneRuntime(this, null, standaloneUrl, standaloneEntryName);
      if (runtime != null) {
        builder.setLynxBackgroundRuntime(runtime);
      }
    }

    if (queryMap.contains("width") && queryMap.contains("height")) {
      builder.setPresetMeasuredSpec(
          View.MeasureSpec.makeMeasureSpec(queryMap.getInt("width", 720), View.MeasureSpec.EXACTLY),
          View.MeasureSpec.makeMeasureSpec(
              queryMap.getInt("height", 1280), View.MeasureSpec.EXACTLY));
    }
    if (queryMap.contains("density")) {
      builder.setDensity(queryMap.getFloat("density", 320) / 160.f);
    }

    if (queryMap.contains("orientation")) {
      switch (queryMap.getString("orientation")) {
        case "portrait":
          setRequestedOrientation(ActivityInfo.SCREEN_ORIENTATION_PORTRAIT);
          break;
        case "landscape":
          setRequestedOrientation(ActivityInfo.SCREEN_ORIENTATION_LANDSCAPE);
          break;
        default:
          setRequestedOrientation(ActivityInfo.SCREEN_ORIENTATION_SENSOR);
          break;
      }
    }

    boolean enableNapiAddon = queryMap.getBoolean("enable_napi_addon", false);

    LynxView lynxView = builder.build(this);
    mLoadingView = new ExplorerLoadingView(this);
    mLoadingView.showDownloading("Lynx");
    mLynxContainer.addView(mLoadingView,
        new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
    final String retryUrl = url;
    boolean transferPlayground = queryMap.getBoolean("transferPlayground", false);
    lynxView.addLynxViewClient(new LynxViewClient() {
      @Override
      public void onLoadSuccess() {
        if (transferPlayground) {
          // A transfer-only bundle may not paint until the first instance is created.
          mLoadingView.setVisibility(View.GONE);
        } else {
          mLoadingView.showRendering("Lynx");
        }
      }

      @Override
      public void onFirstScreen() {
        mLoadingView.setVisibility(View.GONE);
      }

      @Override
      public void onLoadFailed(String message) {
        mLoadingView.showError(message, () -> {
          if (mLynxView != null) {
            mLynxView.destroy();
            mLynxView = null;
          }
          mLynxContainer.removeAllViews();
          openTargetUrl(retryUrl);
          return kotlin.Unit.INSTANCE;
        });
      }
    });
    if (enableNapiAddon) {
      lynxView.addRuntimeLifecycleListener(new com.lynx.jsbridge.RuntimeLifecycleListener() {
        @Override
        public void onRuntimeAttach(long napiEnv, String runtimeType) {
          com.lynx.explorer.modules.LynxNodeAPIModule.putEnv(lynxView.getLynxContext(), napiEnv);
        }

        @Override
        public void onRuntimeDetach() {
          com.lynx.explorer.modules.LynxNodeAPIModule.removeEnv(lynxView.getLynxContext());
        }
      });
    }
    lynxView.updateGlobalProps(getGlobalProps(this, queryMap));
    extraTimingInfo.mPrepareTemplateStart = System.currentTimeMillis();

    mLynxView = lynxView;
    if (transferPlayground) {
      mLynxContainer.addView(new TransferPlaygroundView(this, lynxView, mDarkPlayground),
          new FrameLayout.LayoutParams(
              ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
      renderLynxViewWithUrl(lynxView, url);
    } else {
      renderLynxViewWithUrl(lynxView, url);
      mLynxContainer.addView(lynxView,
          new FrameLayout.LayoutParams(
              queryMap.getInt("width", ViewGroup.LayoutParams.MATCH_PARENT),
              queryMap.getInt("height", ViewGroup.LayoutParams.MATCH_PARENT)));
    }
    mLoadingView.bringToFront();
  }

  private void renderLynxViewWithUrl(LynxView lynxView, String url) {
    final String originalUrl = url;
    // Add a mock initData as example.
    Map<String, Object> initData = new HashMap<>();
    initData.put("mockData", "Hello Lynx Explorer");

    if (isLynxMLUrl(url)) {
      extraTimingInfo.mPrepareTemplateEnd = System.currentTimeMillis();
      lynxView.setExtraTiming(extraTimingInfo);
      String lynxMLUrl = url;
      AbsTemplateProvider templateProvider = LynxEnv.inst().getTemplateProvider();
      templateProvider.loadTemplate(lynxMLUrl, new AbsTemplateProvider.Callback() {
        @Override
        public void onSuccess(byte[] source) {
          runOnUiThread(()
                            -> lynxView.loadLynxML(new String(source, StandardCharsets.UTF_8),
                                lynxMLUrl, TemplateData.fromMap(initData)));
        }

        @Override
        public void onFailed(String message) {
          Log.e(TAG, "Unable to load LynxML source from " + lynxMLUrl + ": " + message);
        }
      });
      return;
    }

    if (isAssetFilename(url)) {
      // get file from asset
      url = getAssetFilename(url);
      // parse url
      String[] strs = url.split("[?]");
      if (strs.length > 1) {
        url = strs[0];
      }
      strs = url.split("[&]");
      if (strs.length > 1) {
        url = strs[0];
      }
      byte[] templateBundleData = readFileFromAssets(this, url);
      if (templateBundleData == null) {
        showLoadErrorWithRetry("The bundle asset could not be read.", originalUrl);
        return;
      }
      mLoadingView.showRendering("Lynx");
      extraTimingInfo.mPrepareTemplateEnd = System.currentTimeMillis();
      lynxView.setExtraTiming(extraTimingInfo);
      lynxView.renderTemplateWithBaseUrl(templateBundleData, initData, url);
    } else if (url.startsWith("https://") || url.startsWith("http://")) {
      extraTimingInfo.mPrepareTemplateEnd = System.currentTimeMillis();
      lynxView.setExtraTiming(extraTimingInfo);
      lynxView.renderTemplateUrl(url, initData);
    } else if (url.startsWith("assets://")) {
      url = url.substring("assets://".length());
      byte[] templateBundleData = readFileFromAssets(this, url);
      if (templateBundleData == null) {
        showLoadErrorWithRetry("The bundle asset could not be read.", originalUrl);
        return;
      }
      mLoadingView.showRendering("Lynx");
      extraTimingInfo.mPrepareTemplateEnd = System.currentTimeMillis();
      lynxView.setExtraTiming(extraTimingInfo);
      lynxView.renderTemplateWithBaseUrl(templateBundleData, initData, url);
    } else {
      Log.i(TAG, "openTargetUrl failed: not supported url.");
      showLoadErrorWithRetry("The bundle URL is not supported.", originalUrl);
    }
  }

  private void showLoadErrorWithRetry(String message, String retryUrl) {
    mLoadingView.showError(message, () -> {
      if (mLynxView != null) {
        mLynxView.destroy();
        mLynxView = null;
      }
      mLynxContainer.removeAllViews();
      openTargetUrl(retryUrl);
      return kotlin.Unit.INSTANCE;
    });
  }

  static boolean isLynxMLUrl(String url) {
    String path = url == null ? null : Uri.parse(url).getPath();
    return path != null && path.toLowerCase(Locale.ROOT).endsWith(".lynxml");
  }

  private TemplateData getGlobalProps(Context context, QueryMapUtils queryMap) {
    DisplayMetrics displayMetrics = DisplayMetricsHolder.getRealScreenDisplayMetrics(context);
    Map globalProps = new HashMap();
    globalProps.put("isNotchScreen", isNotchScreen());
    globalProps.put("screenWidth", displayMetrics.widthPixels / displayMetrics.density);
    globalProps.put("screenHeight", displayMetrics.heightPixels / displayMetrics.density);

    String theme = "Light";
    if ((context.getResources().getConfiguration().uiMode & Configuration.UI_MODE_NIGHT_MASK)
        == Configuration.UI_MODE_NIGHT_YES) {
      theme = "Dark";
    }
    globalProps.put("theme", theme);

    String preferredTheme = getStorageItem("preferredTheme");
    globalProps.put("preferredTheme", preferredTheme);

    if ("dark".equals(mFrontendTheme)) {
      globalProps.put("frontendTheme", "dark");
    } else {
      globalProps.put("frontendTheme", "light");
    }

    queryMap.toMap().forEach((key, value) -> {
      int leadingUnderline = 0;
      while (leadingUnderline < key.length() && key.charAt(leadingUnderline) == '_') {
        leadingUnderline++;
      }
      key = key.substring(leadingUnderline);

      String[] parts = key.split("_");
      String propsKey = parts[0];
      for (int i = 1; i < parts.length; i++) {
        if (parts[i].isEmpty()) {
          continue;
        }
        propsKey += parts[i].substring(0, 1).toUpperCase() + parts[i].substring(1);
      }
      globalProps.put(propsKey, value);
    });

    // Plain Explorer-created LynxView instances do not register Sparkling's
    // spkPipe module yet, even in withSparkling builds. Keep JS navigation on
    // the legacy ExplorerModule path until a view is explicitly wired to Sparkling.
    globalProps.put("sparklingAvailable", false);
    globalProps.put("sparklingNavigation", false);
    globalProps.remove("containerID");
    if (mIsHomepage) {
      globalProps.put("explorerSupportsExplicitRouteOwnership", true);
      globalProps.put("explorerSupportsSparklingContainer", BuildConfig.ENABLE_SPARKLING);
      globalProps.put("explorerPreferredContainer", ExplorerRuntimePreferences.read(this));
      if (BuildConfig.ENABLE_SPARKLING) {
        globalProps.put("explorerSparklingVersion", BuildConfig.SPARKLING_VERSION);
      }
    }

    return TemplateData.fromMap(globalProps);
  }

  public static boolean isAssetFilename(String url) {
    return url.startsWith(URL_PREFIX);
  }

  public static String getAssetFilename(String url) {
    return url.substring(URL_PREFIX.length());
  }

  public static byte[] readFileFromAssets(Context context, String fileName) {
    AssetManager assetManager = context.getAssets();
    ByteArrayOutputStream byteArrayOutputStream = null;
    InputStream inputStream = null;

    try {
      inputStream = assetManager.open(fileName);
      byteArrayOutputStream = new ByteArrayOutputStream();
      byte[] buffer = new byte[1024];
      int length;

      while ((length = inputStream.read(buffer)) != -1) {
        byteArrayOutputStream.write(buffer, 0, length);
      }

      return byteArrayOutputStream.toByteArray();
    } catch (IOException e) {
      e.printStackTrace();
      return null;
    } finally {
      try {
        if (inputStream != null) {
          inputStream.close();
        }
        if (byteArrayOutputStream != null) {
          byteArrayOutputStream.close();
        }
      } catch (IOException e) {
        e.printStackTrace();
      }
    }
  }
}
