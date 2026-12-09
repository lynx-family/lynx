// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

import { AsyncCallback, BusinessError } from '@ohos.base';
import { describe, expect, it } from '@ohos/hypium';
import { LynxResourceModule } from '../../../main/ets/jsbridge/LynxResourceModule';
import { LynxGenericResourceFetcher } from '../../../main/ets/provider/LynxGenericResourceFetcher';
import { LynxResourceAsyncMode, LynxResourceRequest, LynxResourceType } from '../../../main/ets/provider/LynxResourceRequest';
import { LynxContext } from '../../../main/ets/tasm/LynxContext';

class ReadBytesFetcher extends LynxGenericResourceFetcher {
  request?: LynxResourceRequest;
  data = new ArrayBuffer(0);
  error?: BusinessError;
  repeatCompletion = false;

  fetchResource(request: LynxResourceRequest, callback: AsyncCallback<ArrayBuffer>): void {
    this.request = request;
    callback(this.error, this.data);
    if (this.repeatCompletion) {
      callback(undefined, this.data);
    }
  }

  fetchResourcePath(request: LynxResourceRequest, callback: AsyncCallback<string>): void {}
}

export default function LynxResourceModuleTest() {
  describe('LynxResourceModuleTest', () => {
    it('returns the original buffer and forwards the URI in async mode', 0, () => {
      const context = new LynxContext();
      const fetcher = new ReadBytesFetcher();
      fetcher.data = new Uint8Array([0, 128, 255]).buffer;
      context.setGenericResourceFetcher(fetcher);
      const module = new LynxResourceModule(context);
      const url = 'local:///files/animated%20icon.json?v=1#frame';
      let calls = 0;
      module.readBytes(url, null, (data: ArrayBuffer | null) => {
        expect(data === fetcher.data).assertTrue();
        calls++;
      });
      expect(calls).assertEqual(1);
      expect(fetcher.request?.url).assertEqual(url);
      expect(fetcher.request?.type).assertEqual(LynxResourceType.LYNX_RESOURCE_TYPE_GENERIC);
      expect(fetcher.request?.mode).assertEqual(LynxResourceAsyncMode.EXACTLY_ASYNC);
      expect(fetcher.request?.context === context).assertTrue();
    });

    it('preserves an empty buffer in sync mode', 0, () => {
      const context = new LynxContext();
      const fetcher = new ReadBytesFetcher();
      context.setGenericResourceFetcher(fetcher);
      const module = new LynxResourceModule(context);
      let calls = 0;
      module.readBytes('bundle://entry/empty', { sync: true }, (data: ArrayBuffer | null) => {
        expect(data !== null).assertTrue();
        expect(data?.byteLength).assertEqual(0);
        calls++;
      });
      expect(calls).assertEqual(1);
      expect(fetcher.request?.mode).assertEqual(LynxResourceAsyncMode.EXACTLY_SYNC);
    });

    it('reports a fetch error once', 0, () => {
      const context = new LynxContext();
      const fetcher = new ReadBytesFetcher();
      fetcher.error = { code: 1, name: 'ReadError', message: 'Resource is unavailable' };
      fetcher.repeatCompletion = true;
      context.setGenericResourceFetcher(fetcher);
      const module = new LynxResourceModule(context);
      let calls = 0;
      module.readBytes('local:///missing', null, (data: ArrayBuffer | null) => {
        expect(data === null).assertTrue();
        calls++;
      });
      expect(calls).assertEqual(1);
    });
  });
}
