// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import "ExplorerMapView.h"

#import <MapKit/MapKit.h>

#include "lynx_native_view.h"

@interface ExplorerMapView : MKMapView <MKMapViewDelegate>
@property(nonatomic, copy) void (^onSelect)(void);
@end

@implementation ExplorerMapView

- (MKAnnotationView *)mapView:(MKMapView *)mapView viewForAnnotation:(id<MKAnnotation>)annotation {
  if (@available(macOS 11.0, *)) {
    MKMarkerAnnotationView *pin = [[MKMarkerAnnotationView alloc] initWithAnnotation:annotation
                                                                     reuseIdentifier:nil];
    pin.markerTintColor = [NSColor colorWithRed:0.09 green:0.35 blue:0.30 alpha:1];
    pin.titleVisibility = MKFeatureVisibilityVisible;
    return pin;
  }
  return nil;
}

- (void)mapView:(MKMapView *)mapView didSelectAnnotationView:(MKAnnotationView *)view {
  if (self.onSelect) self.onSelect();
}

@end

namespace {
using lynx::pub::LynxValue;

// The desktop embedder has no mobile XElement map provider. Keep this single-stop
// MapKit adapter local to the Explorer showcase.
class ExplorerMap : public lynx::pub::LynxNativeView {
 public:
  explicit ExplorerMap(void *parent) : parent_((__bridge NSView *)parent) {}

  bool OnCreate() override {
    map_ = [[ExplorerMapView alloc] initWithFrame:NSZeroRect];
    map_.delegate = map_;
    map_.onSelect = ^{
      TriggerEvent("clickmarker", LynxValue(LynxValue::kCreateAsMapTag));
    };
    return true;
  }

  void OnAttach() override { [parent_ addSubview:map_]; }
  void OnDetach() override { [map_ removeFromSuperview]; }
  void OnDestroy() override {
    map_.onSelect = nil;
    map_.delegate = nil;
    [map_ removeFromSuperview];
    map_ = nil;
  }

  void OnLayoutChanged(float left, float top, float width, float height,
                       float pixel_ratio) override {
    NSView *parent = parent_;
    CGFloat y = parent.isFlipped ? top : NSHeight(parent.bounds) - top - height;
    map_.frame = NSMakeRect(left, y, width, height);
  }

  void OnPropertiesChanged(const LynxValue &attrs, const LynxValue &events) override {
    auto center = attrs.GetProperty("center");
    auto label = attrs.GetProperty("label").StdString();
    if (!label.empty()) title_ = [NSString stringWithUTF8String:label.c_str()];
    if (center.Type() != lynx_value_undefined && center.Type() != lynx_value_null) {
      CLLocationCoordinate2D coordinate = CLLocationCoordinate2DMake(
          center.GetProperty("latitude").Number(), center.GetProperty("longitude").Number());
      if (!CLLocationCoordinate2DIsValid(coordinate)) return;
      if (point_) [map_ removeAnnotation:point_];
      point_ = [[MKPointAnnotation alloc] init];
      point_.coordinate = coordinate;
      point_.title = title_;
      [map_ addAnnotation:point_];
      [map_ setRegion:MKCoordinateRegionMakeWithDistance(coordinate, 900, 900) animated:NO];
    } else {
      point_.title = title_;
    }
  }

 private:
  __weak NSView *parent_;
  ExplorerMapView *map_;
  MKPointAnnotation *point_;
  NSString *title_;
};
}  // namespace

void RegisterExplorerMap(lynx::pub::LynxView::Builder &builder, NSView *parent) {
  builder.RegisterNativeView<ExplorerMap>("x-explorer-map", (__bridge void *)parent);
}
