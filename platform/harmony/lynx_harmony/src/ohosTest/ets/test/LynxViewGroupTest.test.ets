// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

import { describe, expect, it } from '@ohos/hypium';
import { LynxModuleManager } from '../../../main/ets/jsbridge/LynxModuleManager';
import { LynxContext } from '../../../main/ets/tasm/LynxContext';
import { EmbeddedMode } from '../../../main/ets/tasm/LynxView';
import { DefaultLogicExecutor, EmbeddedView, LynxViewGroup } from '../../../main/ets/tasm/LynxViewGroup';
import { MetaData, TemplateData } from '../../../main/ets/tasm/MetaData';
import { TemplateBundle } from '../../../main/ets/tasm/TemplateBundle';

class TestBundle extends TemplateBundle {
  override isValid(): boolean {
    return true;
  }
}

class RecordingExecutor extends DefaultLogicExecutor {
  starts: number = 0;
  events: string[] = [];

  override get ready(): boolean {
    return this.starts > 0;
  }

  override start(bundle: TemplateBundle, globalProps?: TemplateData): void {
    this.starts++;
  }

  override call(id: number, method: string, args?: Object): void {
    this.events.push(method + id);
  }

  override sendGlobalEvent(id: number, name: string, params: Object[]): void {
    this.events.push(name + id);
  }
}

function makeView(executor: RecordingExecutor): EmbeddedView {
  const context = new LynxContext();
  return new EmbeddedView(executor, new LynxModuleManager(context), context);
}

export default function LynxViewGroupTest() {
  describe('LynxViewGroupTest', () => {
    it('loads the default group without a first screen callback', 0, () => {
      const group = new LynxViewGroup();
      const executor = new RecordingExecutor();
      const view = makeView(executor);
      view.load('template', new MetaData(), new TestBundle(0));
      view.onEvent('tap');
      expect(executor.starts).assertEqual(0);
      view.onTemplateLoaded(group.embeddedMode);
      view.onTemplateLoaded(group.embeddedMode);
      expect(executor.starts).assertEqual(1);
      expect(executor.events.join(',')).assertEqual('onLoad1,tap1');
      executor.destroy();
    });

    it('waits for the first screen when embedded layout reports it', 0, () => {
      for (const mode of [EmbeddedMode.LAYOUT_IN_ELEMENT, EmbeddedMode.FRAGMENT_LAYER_RENDER]) {
        const group = new LynxViewGroup(mode);
        const executor = new RecordingExecutor();
        const view = makeView(executor);
        view.load('template', new MetaData(), new TestBundle(0));
        view.onTemplateLoaded(group.embeddedMode);
        expect(executor.starts).assertEqual(0);
        view.onFirstScreen();
        expect(executor.events.join(',')).assertEqual('onLoad1');
        executor.destroy();
      }
    });

    it('starts once and orders early events after load', 0, () => {
      const executor = new RecordingExecutor();
      const a = makeView(executor);
      const b = makeView(executor);
      a.load('template', new MetaData());
      a.onFirstScreen();
      a.onEvent('tap');
      a.sendGlobalEvent('show', []);
      expect(executor.starts).assertEqual(0);
      a.onBundleReady(new TestBundle(0));
      b.load('template', new MetaData(), new TestBundle(0));
      b.onFirstScreen();
      b.onFirstScreen();
      expect(executor.starts).assertEqual(1);
      expect(executor.events.join(',')).assertEqual('onLoad1,tap1,show1,onLoad2');
      a.detach();
      expect(executor.lookup(1)).assertUndefined();
      expect(executor.lookup(2) === b).assertTrue();
      executor.destroy();
      expect(executor.lookup(2)).assertUndefined();
    });

    it('preserves events before the first async load but drops them on rebind', 0, () => {
      const executor = new RecordingExecutor();
      const view = makeView(executor);
      view.sendGlobalEvent('show', []);
      view.load('template', new MetaData());
      view.onEvent('tap');
      view.onFirstScreen();
      expect(executor.events.length).assertEqual(0);
      view.onBundleReady(new TestBundle(0));
      expect(executor.events.join(',')).assertEqual('onLoad1,show1,tap1');

      view.load('template', new MetaData());
      view.sendGlobalEvent('stale', []);
      view.load('template', new MetaData());
      view.onFirstScreen();
      expect(executor.events.join(',')).assertEqual('onLoad1,show1,tap1,onLoad3');
      executor.destroy();
    });

    it('drops stale events without binding an empty URL on reset before load', 0, () => {
      const executor = new RecordingExecutor();
      const view = makeView(executor);
      view.sendGlobalEvent('stale', []);
      view.update(new TemplateData(), true);
      view.sendGlobalEvent('show', []);
      view.load('template', new MetaData(), new TestBundle(0));
      view.onFirstScreen();
      expect(executor.events.join(',')).assertEqual('onLoad1,show1');
      executor.destroy();
    });

    it('isolates data and invalidates the previous id on reset', 0, () => {
      const executor = new RecordingExecutor();
      const view = makeView(executor);
      view.load('template', new MetaData(new TemplateData('{"old":1}')), new TestBundle(0));
      view.onFirstScreen();
      view.update(new TemplateData('{"patch":2}'), false);
      expect((view.data.data as Record<string, number>)['old']).assertEqual(1);
      expect((view.data.data as Record<string, number>)['patch']).assertEqual(2);
      view.update(new TemplateData('{"new":3}'), true);
      expect((view.data.data as Record<string, number>)['old']).assertUndefined();
      expect(executor.lookup(1)).assertUndefined();
      expect(executor.lookup(2) === view).assertTrue();
      expect(executor.events.join(',')).assertEqual('onLoad1,onDataChanged1,onLoad2');
      executor.destroy();
    });

    it('discards queued events on detach and rejects a different template', 0, () => {
      const executor = new RecordingExecutor();
      const view = makeView(executor);
      view.load('template', new MetaData());
      view.onEvent('tap');
      view.detach();
      view.onBundleReady(new TestBundle(0));
      view.onFirstScreen();
      view.load('other', new MetaData(), new TestBundle(0));
      view.onFirstScreen();
      expect(executor.starts).assertEqual(0);
      expect(executor.events.length).assertEqual(0);
      executor.destroy();
      executor.destroy();
    });
  });
}
