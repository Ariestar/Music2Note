#include "AquilaFft.h"
#include <algorithm>
#include <cmath>
#include <iostream>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

const ComplexType AquilaFft::j(0, 1);
const double AquilaFft::LN_2 = 0.69314718055994530941723212145818;

AquilaFft::AquilaFft(std::size_t length) : N(length), fftWiCache()
{
}

AquilaFft::~AquilaFft()
{
    clearFftWiCache();
}

SpectrumType AquilaFft::fft(const SampleType x[])
{
    SpectrumType spectrum(N);

    // bit-reversing the samples - a requirement of radix-2
    // instead of reversing in place, put the samples to result array
    unsigned int a = 1, b = 0, c = 0;
    std::copy(x, x + N, std::begin(spectrum));
    for (b = 1; b < N; ++b)
    {
        if (b < a)
        {
            spectrum[a - 1] = x[b - 1];
            spectrum[b - 1] = x[a - 1];
        }
        c = N / 2;
        while (c < a)
        {
            a -= c;
            c /= 2;
        }
        a += c;
    }

    // FFT calculation using "butterflies"
    // code ported from Matlab, based on book by Tomasz P. Zielinski

    // FFT stages count
    unsigned int numStages = static_cast<unsigned int>(
        std::log(static_cast<double>(N)) / LN_2);

    // L = 2^k - DFT block length and offset
    // M = 2^(k-1) - butterflies per block, butterfly width
    // p - butterfly index
    // q - block index
    // r - index of sample in butterfly
    // Wi - starting value of Fourier base coefficient
    unsigned int L = 0, M = 0, p = 0, q = 0, r = 0;
    ComplexType Wi(0, 0), Temp(0, 0);

    ComplexType** Wi_cache = getCachedFftWi(numStages);

    // iterate over the stages
    for (unsigned int k = 1; k <= numStages; ++k)
    {
        L = 1 << k;
        M = 1 << (k - 1);
        Wi = Wi_cache[k][0];

        // iterate over butterflies
        for (p = 1; p <= M; ++p)
        {
            // iterate over blocks
            for (q = p; q <= N; q += L)
            {
                r = q + M;
                Temp = spectrum[r - 1] * Wi;
                spectrum[r - 1] = spectrum[q - 1] - Temp;
                spectrum[q - 1] = spectrum[q - 1] + Temp;
            }
            Wi = Wi_cache[k][p];
        }
    }

    return spectrum;
}

void AquilaFft::ifft(SpectrumType spectrum, double x[])
{
    SpectrumType spectrumCopy(spectrum);
    unsigned int a = 1, b = 0, c = 0;
    for (b = 1; b < N; ++b)
    {
        if (b < a)
        {
            spectrumCopy[a - 1] = spectrum[b - 1];
            spectrumCopy[b - 1] = spectrum[a - 1];
        }
        c = N / 2;
        while (c < a)
        {
            a -= c;
            c /= 2;
        }
        a += c;
    }

    unsigned int numStages = static_cast<unsigned int>(
        std::log(static_cast<double>(N)) / LN_2);
    unsigned int L = 0, M = 0, p = 0, q = 0, r = 0;
    ComplexType Wi(0, 0), Temp(0, 0);
    ComplexType** Wi_cache = getCachedFftWi(numStages);
    for (unsigned int k = 1; k <= numStages; ++k)
    {
        L = 1 << k;
        M = 1 << (k - 1);
        Wi = -Wi_cache[k][0];
        for (p = 1; p <= M; ++p)
        {
            for (q = p; q <= N; q += L)
            {
                r = q + M;
                Temp = spectrumCopy[r - 1] * Wi;
                spectrumCopy[r - 1] = spectrumCopy[q - 1] - Temp;
                spectrumCopy[q - 1] = spectrumCopy[q - 1] + Temp;
            }
            Wi = -Wi_cache[k][p];
        }
    }

    for (unsigned int k = 0; k < N; ++k)
    {
        x[k] = std::abs(spectrumCopy[k]) / static_cast<double>(N);
    }
}

ComplexType** AquilaFft::getCachedFftWi(unsigned int numStages)
{
    fftWiCacheKeyType key = numStages;
    // cache hit, return immediately
    if (fftWiCache.find(key) != fftWiCache.end())
    {
        return fftWiCache[key];
    }

    // nothing in cache, calculate twiddle factors
    ComplexType** Wi = new ComplexType*[numStages + 1];
    for (unsigned int k = 1; k <= numStages; ++k)
    {
        // L = 2^k - DFT block length and offset
        // M = 2^(k-1) - butterflies per block, butterfly width
        // W - Fourier base multiplying factor
        unsigned int L = 1 << k;
        unsigned int M = 1 << (k - 1);
        ComplexType W = std::exp((-j) * 2.0 * M_PI / static_cast<double>(L));
        Wi[k] = new ComplexType[M + 1];
        Wi[k][0] = ComplexType(1.0);
        for (unsigned int p = 1; p <= M; ++p)
        {
            Wi[k][p] = Wi[k][p - 1] * W;
        }
    }

    // store in cache and return
    fftWiCache[key] = Wi;

    return Wi;
}

void AquilaFft::clearFftWiCache()
{
    for (auto it = fftWiCache.begin(); it != fftWiCache.end(); it++)
    {
        ComplexType** c = it->second;
        unsigned int numStages = it->first;
        for (unsigned int i = 1; i <= numStages; ++i)
        {
            delete[] c[i];
        }

        delete[] c;
    }
}
