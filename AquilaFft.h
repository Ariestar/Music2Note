#pragma once

#include <vector>
#include <complex>
#include <map>
#include <cmath>

// Define types used in Aquila
typedef double SampleType;
typedef std::complex<double> ComplexType;
typedef std::vector<ComplexType> SpectrumType;

/**
 * A custom implementation of FFT radix-2 algorithm.
 * Ported from Aquila DSP library.
 */
class AquilaFft
{
public:
    /**
     * Initializes the transform for a given input length.
     * @param length input signal size (usually a power of 2)
     */
    AquilaFft(std::size_t length);

    ~AquilaFft();

    /**
     * Applies the forward FFT transform.
     * @param x input signal array
     * @return calculated spectrum
     */
    SpectrumType fft(const SampleType x[]);

    /**
     * Applies the inverse FFT transform.
     * @param spectrum input spectrum
     * @param x output signal array
     */
    void ifft(SpectrumType spectrum, double x[]);

private:
    std::size_t N;

    static const ComplexType j;
    static const double LN_2;

    typedef unsigned int fftWiCacheKeyType;
    typedef std::map<fftWiCacheKeyType, ComplexType**> fftWiCacheType;
    fftWiCacheType fftWiCache;

    ComplexType** getCachedFftWi(unsigned int numStages);
    void clearFftWiCache();
};
