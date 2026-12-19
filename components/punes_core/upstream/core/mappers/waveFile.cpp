/* Modified for p4x-nes in 2026: see AGENTS.md and the version control history. */
#include "waveFile.h"

WaveFiles waveFiles;

WaveFile::WaveFile(const int16_t* _data, size_t _size, int _rate) {
	rate =_rate;
	bits =16;
	channels =1;
	fetchRate =1789773;
	fetchCount =0;
	channels =1;
	position =0;
	data.assign(_data, _data +_size);
	finished =false;
}

void WaveFile::setFetchRate (int _rate) {
	fetchRate =_rate;
}

bool WaveFile::isFinished () {
	return finished;
}

void WaveFile::restart () {
	position =0;
	fetchCount =0;
	finished =false;
}

int WaveFile::getNextSample () {
	int result =0;

	finished =position >=data.size();
	if (!finished) {
		result =data[position];
		fetchCount +=rate;
		while (fetchCount >=fetchRate) {
			position++;
			fetchCount -=fetchRate;
		}
		finished =position >=data.size();
	}
	return result;
}

