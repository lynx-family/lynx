// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
package com.lynx.explorer.transfer;

import android.content.Context;
import android.content.res.ColorStateList;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.RippleDrawable;
import android.text.InputType;
import android.view.ContextThemeWrapper;
import android.view.Gravity;
import android.view.View;
import android.widget.AdapterView;
import android.widget.ArrayAdapter;
import android.widget.Button;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.Spinner;
import android.widget.TextView;
import androidx.annotation.Nullable;
import com.lynx.react.bridge.JavaOnlyArray;
import com.lynx.react.bridge.JavaOnlyMap;
import com.lynx.tasm.LynxView;
import com.lynx.tasm.LynxViewClient;
import com.lynx.tasm.transfer.LynxTransferredView;
import java.util.Iterator;
import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

/** Native controls for creating and editing managed transfers on one LynxView. */
public final class TransferPlaygroundView extends LinearLayout {
  private final LynxView mOwner;
  private final EditText mComponentName;
  private final EditText mInitialProps;
  private final EditText mInstanceProps;
  private final Spinner mSelection;
  private final ArrayAdapter<Instance> mInstances;
  private final LinearLayout mCards;
  private final LinearLayout mInstanceControls;
  private final TextView mEmpty;
  private final int mSurface;
  private final int mField;
  private final int mText;
  private final int mSecondary;
  private final int mAccent;
  private int mNextInstance;
  @Nullable private Instance mEditing;

  private static final class Instance {
    final String label;
    final LynxTransferredView view;
    String appliedProps;

    Instance(String label, LynxTransferredView view, String appliedProps) {
      this.label = label;
      this.view = view;
      this.appliedProps = appliedProps;
    }

    @Override
    public String toString() {
      return label;
    }
  }

  public TransferPlaygroundView(Context context, LynxView owner, boolean dark) {
    super(context);
    mOwner = owner;
    // Match the Explorer homepage's page, card, input and primary action colors.
    setBackgroundColor(dark ? 0xff181d25 : 0xfff0f2f5);
    mSurface = dark ? 0xff282e38 : Color.WHITE;
    mField = dark ? 0xff383f4a : 0xfff0f2f5;
    mText = dark ? Color.WHITE : Color.BLACK;
    mSecondary = dark ? 0xffaeb4be : 0xff61666e;
    mAccent = dark ? 0xffff6448 : 0xffff351a;
    setOrientation(VERTICAL);
    addView(owner, new LayoutParams(LayoutParams.MATCH_PARENT, 1));

    ScrollView scroll = new ScrollView(context);
    scroll.setFillViewport(true);
    addView(scroll, new LayoutParams(LayoutParams.MATCH_PARENT, 0, 1));
    LinearLayout page = new LinearLayout(context);
    page.setOrientation(VERTICAL);
    page.setPadding(dp(16), dp(8), dp(16), dp(20));
    page.setFocusableInTouchMode(true);
    scroll.addView(page);
    TextView title = label("Transfer playground", 20, mText);
    title.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
    page.addView(title);

    LinearLayout form = addCard(page);
    form.addView(label("Component name", 15, mText));
    mComponentName = addField(form, "Registered component name");
    mComponentName.setSingleLine();
    mInitialProps = addPropsField(form, "Initial props", "JSON object (optional)");
    Button create = action("Create instance", true, this::createTransfer);
    create.setEnabled(false);
    form.addView(create, spaced(12));

    LinearLayout instances = addCard(page);
    instances.addView(label("Instances", 16, mText));
    mEmpty = label("Created instances will appear here.", 14, mSecondary);
    instances.addView(mEmpty, spaced(8));
    mInstanceControls = new LinearLayout(context);
    mInstanceControls.setOrientation(VERTICAL);
    mInstanceControls.setVisibility(GONE);
    instances.addView(mInstanceControls, spaced(8));
    Context spinnerContext = new ContextThemeWrapper(
        context, dark ? android.R.style.Theme_Material : android.R.style.Theme_Material_Light);
    mSelection = new Spinner(spinnerContext, Spinner.MODE_DROPDOWN);
    mSelection.setMinimumHeight(dp(48));
    mSelection.setContentDescription("Selected transfer instance");
    mInstances = new ArrayAdapter<>(spinnerContext, android.R.layout.simple_spinner_item);
    mInstances.setDropDownViewResource(android.R.layout.simple_spinner_dropdown_item);
    mSelection.setAdapter(mInstances);
    mInstanceControls.addView(mSelection);
    mInstanceProps =
        addPropsField(mInstanceControls, "Selected instance props", "Full JSON object");
    mSelection.setOnItemSelectedListener(new AdapterView.OnItemSelectedListener() {
      @Override
      public void onItemSelected(AdapterView<?> parent, View view, int position, long id) {
        editInstance(mInstances.getItem(position));
      }

      @Override
      public void onNothingSelected(AdapterView<?> parent) {
        editInstance(null);
      }
    });
    LinearLayout actions = new LinearLayout(context);
    mInstanceControls.addView(actions, spaced(8));
    addSecondaryAction(actions, "Update props", () -> applyProps(false));
    addSecondaryAction(actions, "Reload", () -> applyProps(true));
    addSecondaryAction(actions, "Remove", this::removeTransfer);
    mCards = new LinearLayout(context);
    mCards.setOrientation(VERTICAL);
    // Unstyled transfer content uses black text; keep its canvas independent of the host theme.
    mCards.setBackground(rounded(Color.WHITE, 12));
    mCards.setClipToOutline(true);
    page.addView(mCards, spaced(12));

    owner.addLynxViewClient(new LynxViewClient() {
      @Override
      public void onLoadSuccess() {
        post(() -> create.setEnabled(true));
      }
    });
  }

  private int dp(int value) {
    return Math.round(value * getResources().getDisplayMetrics().density);
  }

  private LayoutParams spaced(int top) {
    LayoutParams params = new LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.WRAP_CONTENT);
    params.topMargin = dp(top);
    return params;
  }

  private GradientDrawable rounded(int color, int radius) {
    GradientDrawable background = new GradientDrawable();
    background.setColor(color);
    background.setCornerRadius(dp(radius));
    return background;
  }

  private LinearLayout addCard(LinearLayout page) {
    LinearLayout card = new LinearLayout(getContext());
    card.setOrientation(VERTICAL);
    card.setPadding(dp(16), dp(16), dp(16), dp(16));
    card.setBackground(rounded(mSurface, 12));
    page.addView(card, spaced(12));
    return card;
  }

  private TextView label(String text, int size, int color) {
    TextView label = new TextView(getContext());
    label.setText(text);
    label.setTextColor(color);
    label.setTextSize(size);
    return label;
  }

  private EditText addField(LinearLayout form, String hint) {
    EditText field = new EditText(getContext());
    field.setHint(hint);
    field.setTextSize(15);
    field.setTextColor(mText);
    field.setHintTextColor(mSecondary);
    field.setBackground(rounded(mField, 8));
    field.setPadding(dp(12), dp(8), dp(12), dp(8));
    field.setMinHeight(dp(48));
    form.addView(field, spaced(6));
    return field;
  }

  private EditText addPropsField(LinearLayout card, String title, String hint) {
    TextView caption = label(title, 15, mText);
    card.addView(caption, spaced(12));
    EditText field = addField(card, hint);
    field.setId(View.generateViewId());
    caption.setLabelFor(field.getId());
    field.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_MULTI_LINE
        | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
    field.setMaxLines(3);
    field.setTypeface(Typeface.MONOSPACE);
    return field;
  }

  private void editInstance(@Nullable Instance instance) {
    if (mEditing != instance) {
      mEditing = instance;
      mInstanceProps.setError(null);
      mInstanceProps.setText(instance == null ? "" : instance.appliedProps);
    }
  }

  private Button action(String title, boolean primary, Runnable callback) {
    Button button = new Button(getContext());
    button.setText(title);
    button.setTextSize(15);
    button.setAllCaps(false);
    button.setMinHeight(dp(48));
    button.setMinWidth(0);
    button.setGravity(Gravity.CENTER);
    button.setPadding(dp(4), 0, dp(4), 0);
    button.setTextColor(primary ? Color.WHITE : mText);
    button.setStateListAnimator(null);
    button.setBackground(new RippleDrawable(
        ColorStateList.valueOf(0x33000000), rounded(primary ? mAccent : mField, 8), null));
    button.setOnClickListener(view -> callback.run());
    return button;
  }

  private void addSecondaryAction(LinearLayout row, String title, Runnable callback) {
    LayoutParams params = new LayoutParams(0, LayoutParams.WRAP_CONTENT, 1);
    if (row.getChildCount() > 0)
      params.setMarginStart(dp(6));
    row.addView(action(title, false, callback), params);
  }

  private void createTransfer() {
    String name = mComponentName.getText().toString().trim();
    if (name.isEmpty()) {
      mComponentName.setError("Enter a registered component name");
      return;
    }
    String json = mInitialProps.getText().toString().trim();
    if (json.isEmpty())
      json = "{}";
    JavaOnlyMap props = readProps(mInitialProps, json);
    if (props == null) {
      return;
    }
    LynxTransferredView view;
    try {
      view = mOwner.loadTransfer(name, props);
    } catch (IllegalStateException error) {
      mComponentName.setError(error.getMessage());
      return;
    }
    mCards.addView(view, new LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.WRAP_CONTENT));
    Instance instance = new Instance(name + " #" + ++mNextInstance, view, json);
    mInstances.add(instance);
    mSelection.setSelection(mInstances.getCount() - 1);
    editInstance(instance);
    mInstanceControls.setVisibility(VISIBLE);
    mEmpty.setVisibility(GONE);
  }

  private void applyProps(boolean reload) {
    Instance instance = mEditing;
    if (instance == null || instance != mSelection.getSelectedItem())
      return;
    String json = mInstanceProps.getText().toString().trim();
    JavaOnlyMap props = readProps(mInstanceProps, json);
    if (props == null)
      return;
    if (reload) {
      instance.view.reload(props);
    } else {
      instance.view.updateProps(props);
    }
    instance.appliedProps = json;
  }

  private void removeTransfer() {
    int index = mSelection.getSelectedItemPosition();
    Instance instance = (Instance) mSelection.getSelectedItem();
    if (instance == null)
      return;
    instance.view.release();
    mCards.removeView(instance.view);
    mInstances.remove(instance);
    if (mInstances.isEmpty()) {
      editInstance(null);
      mInstanceControls.setVisibility(GONE);
      mEmpty.setVisibility(VISIBLE);
    } else {
      int next = Math.min(index, mInstances.getCount() - 1);
      mSelection.setSelection(next);
      editInstance(mInstances.getItem(next));
    }
  }

  @Nullable
  private static JavaOnlyMap readProps(EditText field, String json) {
    try {
      return readObject(new JSONObject(json));
    } catch (JSONException error) {
      field.setError("Enter a JSON object");
      return null;
    }
  }

  private static JavaOnlyMap readObject(JSONObject object) throws JSONException {
    JavaOnlyMap map = new JavaOnlyMap();
    for (Iterator<String> keys = object.keys(); keys.hasNext();) {
      String key = keys.next();
      map.put(key, readValue(object.get(key)));
    }
    return map;
  }

  @Nullable
  private static Object readValue(Object value) throws JSONException {
    if (value == JSONObject.NULL) {
      return null;
    }
    if (value instanceof JSONObject) {
      return readObject((JSONObject) value);
    }
    if (value instanceof JSONArray) {
      JSONArray json = (JSONArray) value;
      JavaOnlyArray array = new JavaOnlyArray();
      for (int index = 0; index < json.length(); index++) {
        array.add(readValue(json.get(index)));
      }
      return array;
    }
    return value;
  }
}
