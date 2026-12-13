# Provider playback scope

SONIT aims for ad-free music listening through official provider integrations. The current executable plays a silent demo. Its command palette exposes only operations available in the current session.

## Spotify

Spotify Platform music streaming requires a Premium account. The developer policy also restricts products that integrate Spotify with streams or content from another service. A shared Spotify and YouTube Music streaming product therefore needs a provider-approved design before implementation. [Spotify Developer Policy, sections III and IV](https://developer.spotify.com/policy)

## YouTube Music

YouTube Music Premium provides ad-free music in the official player. YouTube API clients must preserve ads and the visible player, and the developer policy prohibits separating the audio from a video. A Premium subscription alone does not authorize feeding YouTube audio into SONIT's GStreamer pipeline. Opening a track in the official player is a candidate for evaluation. [YouTube Premium benefits](https://support.google.com/youtube/answer/6308116) · [YouTube API developer policies](https://developers.google.com/youtube/terms/developer-policies)
