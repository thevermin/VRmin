# Added to VeRantyx's NativeARM/host/Makefile: SVR is this folder, OPENVR Valve's OpenVR SDK
SVR_OBJS := $(OUT)/svr/linux.o $(OUT)/svr/driver.o
SHARED   := $(RT_OBJS) $(filter-out $(OUT)/alyx_host.c.o,$(HOST_OBJS)) $(VRRT_OBJS) $(FOZ_OBJS)
$(OUT)/svr/%.o: $(SVR)/%.c $(SVR)/linux.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -I. -I$(SVR) -Werror -c -o $@ $<
$(OUT)/svr/%.o: $(SVR)/%.cpp
	@mkdir -p $(dir $@)
	clang++ -std=c++17 -O2 -Wall -arch arm64 -mmacosx-version-min=$(MACOS_MIN) -DVRMIN_HOST -I$(SVR) -I$(KL)/runtime -I$(VRRT_DIR) -I$(VRRT_DIR)/openvr -I$(OPENVR)/headers -c -o $@ $<
$(OUT)/svr_host: $(OUT)/svr/svr_host.o $(SVR_OBJS) $(SHARED)
	clang++ -arch arm64 -mmacosx-version-min=$(MACOS_MIN) -g -o $@ $^ $(LDLIBS)
$(OUT)/svr_game: $(OUT)/svr/game_mac.o $(OUT)/svr/client.o $(OUT)/svr/linux.o $(SHARED)
	clang++ -arch arm64 -mmacosx-version-min=$(MACOS_MIN) -g -o $@ $^ $(LDLIBS)
# alyx_host with its controllers through SteamVR
$(OUT)/alyx_svr: $(OUT)/alyx_host.c.o $(OUT)/svr/input.o $(OUT)/svr/client.o $(OUT)/svr/linux.o $(SHARED)
	clang++ -arch arm64 -mmacosx-version-min=$(MACOS_MIN) -g -o $@ $^ $(LDLIBS)
$(OUT)/svr/input.o: $(SVR)/input.cpp $(SVR)/client.h $(SVR)/../../mac/steamvr/hand_skeleton.h $(VRRT_HDRS)
	@mkdir -p $(dir $@)
	clang++ $(CXXFLAGS) -I$(SVR) -I$(SVR)/../../mac/steamvr -c -o $@ $<
