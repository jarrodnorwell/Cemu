#import "CemuGame+Internal.h"

@implementation CemuGame

- (instancetype)initWithGame:(const bridge::Game &)game
{
	if ((self = [super init]))
	{
		_titleID = game.titleId;
		_titleIDString = [NSString stringWithFormat:@"%016llx", (unsigned long long)game.titleId];
		NSString *path = [NSString stringWithUTF8String:game.path.c_str()] ?: @"";
		NSString *name = [NSString stringWithUTF8String:game.name.c_str()];
		_name = name.length > 0 ? [name copy] : [path.lastPathComponent copy];
		_fileURL = [NSURL fileURLWithPath:path];
		_region = (CemuGameRegion)game.region;
		_version = game.version;
		_hasUpdate = game.hasUpdate;
		_hasDLC = game.hasDLC;
	}
	return self;
}

- (BOOL)isEqual:(id)object
{
	return [object isKindOfClass:[CemuGame class]] && ((CemuGame *)object).titleID == self.titleID;
}

- (NSUInteger)hash
{
	return (NSUInteger)self.titleID;
}

- (NSString *)description
{
	return [NSString stringWithFormat:@"<CemuGame %@ \"%@\" v%lu>", self.titleIDString, self.name, (unsigned long)self.version];
}

@end
