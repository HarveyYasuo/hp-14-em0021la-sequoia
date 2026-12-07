// Non-experimental build: the VCN VideoToolbox opt-in never exposes video.
bool vcnBackendVideoHooksReady() {
	return false;
}
