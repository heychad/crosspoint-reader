#pragma once

class GfxRenderer;
class Page;

int publisherPageGutter(const GfxRenderer& renderer);
void drawPublisherPageMarkers(const GfxRenderer& renderer, const Page& page, int contentTop, int contentBottom,
                              int contentLeft);
