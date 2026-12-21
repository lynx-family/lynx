// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

import lynx from 'liblynx.so';

export class LynxGroup {
  public static SINGLE_GROUP: string = "-1";
  private static sNextID: number = 0;
  public preloadJSPaths: string[] = [];
  // On HarmonyOS, we recommend using the system's built-in JSVM engine.
  // Therefore, enableDynamicV8 and enableHarmonyJSVM have the same effect, and
  // the HarmonyOS JSVM will ultimately be used as the JS Runtime.
  public enableDynamicV8: boolean = false;
  public enableHarmonyJSVM: boolean = false;
  public enableJSGroupThread: boolean = false;
  public jsGroupThreadName?: string = undefined;
  // Whether pages in this group use the new "shared Isolate/VM + per-page isolated Context"
  // scheme instead of the legacy cross-page shared Context. Only takes effect for shared groups
  // (id != SINGLE_GROUP). Defaults to false to keep existing behavior.
  public enableNewShareGroup: boolean = false;
  private id: string;
  private whiteBoard: lynx.LynxWhiteBoard | undefined = undefined;

  private constructor(id: string) {
    this.id = id;
    this.whiteBoard = new lynx.LynxWhiteBoard();
  }

  public static copy(other?: LynxGroup): LynxGroup | undefined {
    let group: LynxGroup | undefined = undefined;
    if (other) {
      group = new LynxGroup(other.id);
      group.preloadJSPaths = other.preloadJSPaths;
      group.enableDynamicV8 = other.enableDynamicV8;
      group.enableHarmonyJSVM = other.enableHarmonyJSVM;
      group.enableJSGroupThread = other.enableJSGroupThread;
      group.jsGroupThreadName = other.jsGroupThreadName;
      group.enableNewShareGroup = other.enableNewShareGroup;
      group.whiteBoard = other.whiteBoard;
    }
    return group;
  }

  static createSingleLynxGroup(): LynxGroup {
    return new LynxGroup(LynxGroup.SINGLE_GROUP);
  }

  /**
   * Uses a nonempty name as the runtime group ID. Omit it or pass an empty string
   * for an auto-incremented numeric ID. "-1" is reserved for single groups.
   */
  static createSharedLynxGroup(groupName?: string): LynxGroup {
    return new LynxGroup(groupName || LynxGroup.generateID());
  }

  private static generateID() {
    let id: string = "" + LynxGroup.sNextID;
    LynxGroup.sNextID++;
    return id;
  }

  public isSingleGroup(): boolean {
    return this.id == LynxGroup.SINGLE_GROUP;
  }

  public getGroupID(): string {
    return this.id;
  }

  public getJSGroupThreadNameOrDefault(): string {
    return this.jsGroupThreadName !== undefined && this.jsGroupThreadName.length > 0
      ? this.jsGroupThreadName
      : this.id;
  }

  /** @internal */
  public getWhiteBoard(): lynx.LynxWhiteBoard | undefined {
    return this.whiteBoard;
  }
}
