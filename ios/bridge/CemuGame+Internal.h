#import <CemuCore/CemuGame.h>
#import <CemuCore/CemuInput.h>

#include "BridgeCore.h"

NS_ASSUME_NONNULL_BEGIN

@interface CemuGame ()
- (instancetype)initWithGame:(const bridge::Game &)game;
@end

@interface CemuInput ()
- (instancetype)initPrivate;
@end

NS_ASSUME_NONNULL_END
