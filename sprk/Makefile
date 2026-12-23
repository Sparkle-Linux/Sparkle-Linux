CXX = g++
CXXFLAGS = -O2
LDFLAGS = -lcurl -larchive
SRC = fetch.cpp install.cpp
TARGET = sprk

all: $(TARGET)

$(TARGET): $(SRC)
	$(CXX) $(CXXFLAGS) $(SRC) $(LDFLAGS) -o $(TARGET)

install: $(TARGET)
	install -Dm755 $(TARGET) $(DESTDIR)/usr/bin/$(TARGET)
	install -d $(DESTDIR)/etc/sprk
	@if [ ! -f $(DESTDIR)/etc/sprk/mirrorlist.txt ]; then \
		install -Dm644 mirrorlist.txt $(DESTDIR)/etc/sprk/mirrorlist.txt; \
	fi

clean:
	rm -f $(TARGET)
